#!/bin/bash
# Startup script for ephemeral GCP Spot GitHub Actions CI runner VMs.
# Reads parameters from GCE instance metadata (no secrets in git), installs
# Docker + runner dependencies, pre-pulls the cached Debian CI image from
# Artifact Registry as `p521-ci-debian:local`, and starts N GitHub Actions
# runner workers bound to this exact workflow run's unique label.
set -euo pipefail

meta() {
    curl -fsSL -H "Metadata-Flavor: Google" \
        "http://metadata.google.internal/computeMetadata/v1/instance/attributes/$1" 2>/dev/null || true
}

GH_REPO="$(meta gh-repo)"
GH_REG_TOKEN="$(meta gh-reg-token)"
RUNNER_LABEL="$(meta runner-label)"
RUNNER_ARCH="$(meta runner-arch)"
WORKER_COUNT="$(meta worker-count)"
AR_IMAGE="$(meta ar-image)"
MAX_MINUTES="$(meta max-minutes)"
MAX_MINUTES="${MAX_MINUTES:-90}"
WORKER_COUNT="${WORKER_COUNT:-4}"

# 1. Hard OS-level safety TTL so a crashed workflow can never leave a VM running.
shutdown -P +"${MAX_MINUTES}" "p521-ci ephemeral runner hard safety TTL reached" || true

# 2. Match GHA sanitizer mmap_rnd_bits workaround.
sysctl -w vm.mmap_rnd_bits=28 || true

# 3. Install Docker and minimal host tools.
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends \
    ca-certificates curl git jq docker.io >/dev/null
systemctl enable --now docker || true

# 4. Create non-root `runner` user with Docker and passwordless sudo access.
id -u runner >/dev/null 2>&1 || useradd -m -s /bin/bash runner
usermod -aG docker runner
echo 'runner ALL=(ALL) NOPASSWD:ALL' > /etc/sudoers.d/runner
chmod 440 /etc/sudoers.d/runner

# 5. Mount fast tmpfs for runner work directories when RAM >= 48 GiB.
mkdir -p /opt/runner-work
MEM_KB="$(awk '/MemTotal/ {print $2}' /proc/meminfo)"
if [ "${MEM_KB:-0}" -ge 48000000 ]; then
    mount -t tmpfs -o size=48G tmpfs /opt/runner-work || true
fi
chown runner:runner /opt/runner-work

# 6. Pre-pull cached Debian CI image from Artifact Registry via VM OAuth token.
if [ -n "${AR_IMAGE}" ]; then
    AR_HOST="${AR_IMAGE%%/*}"
    ACCESS_TOKEN="$(curl -fsSL -H "Metadata-Flavor: Google" \
        "http://metadata.google.internal/computeMetadata/v1/instance/service-accounts/default/token" \
        | jq -r '.access_token // empty')"
    if [ -n "${ACCESS_TOKEN}" ]; then
        echo "${ACCESS_TOKEN}" | docker login -u oauth2accesstoken --password-stdin "https://${AR_HOST}" || true
        if docker pull "${AR_IMAGE}"; then
            docker tag "${AR_IMAGE}" p521-ci-debian:local
            echo "[startup] Pre-pulled ${AR_IMAGE} -> p521-ci-debian:local"
        else
            echo "[startup] Cached image ${AR_IMAGE} not found; jobs will build from Dockerfile"
        fi
    fi
fi

# 7. Download official GitHub Actions runner binary once.
RUNNER_VER="$(meta runner-version)"
if [ -z "${RUNNER_VER}" ]; then
    RUNNER_VER="$(curl -fsSL https://api.github.com/repos/actions/runner/releases/latest 2>/dev/null \
        | jq -r '.tag_name // empty' | sed 's/^v//' || true)"
fi
RUNNER_VER="${RUNNER_VER:-2.339.0}"
TARBALL="actions-runner-linux-${RUNNER_ARCH}-${RUNNER_VER}.tar.gz"
mkdir -p /opt/runner-base
curl -fsSL "https://github.com/actions/runner/releases/download/v${RUNNER_VER}/${TARBALL}" \
    -o "/tmp/${TARBALL}"
tar -xzf "/tmp/${TARBALL}" -C /opt/runner-base
rm -f "/tmp/${TARBALL}"
# Install .NET runtime deps bundled with actions/runner.
/opt/runner-base/bin/installdependencies.sh >/dev/null 2>&1 || true

# 8. Spawn N independent runner workers in parallel bound strictly to this run's label.
HOST_SHORT="$(hostname -s)"
for i in $(seq 1 "${WORKER_COUNT}"); do
    (
        RDIR="/opt/runner-${i}"
        WDIR="/opt/runner-work/w${i}"
        cp -a /opt/runner-base "${RDIR}"
        mkdir -p "${WDIR}"
        chown -R runner:runner "${RDIR}" "${WDIR}"
        su - runner -c "cd '${RDIR}' && ./config.sh \
            --url 'https://github.com/${GH_REPO}' \
            --token '${GH_REG_TOKEN}' \
            --name '${HOST_SHORT}-w${i}' \
            --labels '${RUNNER_LABEL}' \
            --work '${WDIR}' \
            --disableupdate \
            --unattended \
            --replace" >/var/log/runner-cfg-${i}.log 2>&1
        nohup su - runner -c "cd '${RDIR}' && ./run.sh" >/var/log/runner-${i}.log 2>&1 </dev/null &
    ) &
done
wait

echo "[startup] Started ${WORKER_COUNT} GitHub Actions runners with label ${RUNNER_LABEL}"

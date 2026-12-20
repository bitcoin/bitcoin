# Ephemeral GCP Spot Runner Setup for `rbitcoin-org/libsecp521r1`

This repository's `.github/workflows/ci.yml` runs the full Linux x86_64 and ARM64
CI matrix (including Valgrind `ctime_tests`, MSan, ASan/UBSan, QEMU cross-arch,
and CMake/Autotools builds) on ephemeral GCP Spot VMs orchestrated by
`p521/ci/gcp_ci.py` and `p521/ci/gcp_worker.py` (with macOS and Windows running on
GitHub-hosted runners).

`p521-bench.yml` (cross-platform P-521 tests, Valgrind `ctime_tests`, and
`secp521r1` vs `secp256k1` benchmarks) runs exclusively on GitHub-hosted runners
and requires **no GCP configuration** — just enable GitHub Actions on the repo.

---

## 0. Enable GitHub Actions on `rbitcoin-org/libsecp521r1`

In GitHub **Settings -> Actions -> General**:
1. Select **Allow all actions and reusable workflows** (or your org policy).
2. Under **Fork pull request workflows from outside collaborators**, select
   **Require approval for all outside collaborators** (prevents untrusted PRs
   from triggering GCP runners).

---

## 1. Option A: Reuse Your Existing `libbkcurves-ci` GCP Project (Recommended)

If you already have `libbkcurves-ci` configured with a $40/month budget, raised
vCPU quota, and cached Artifact Registry Docker images (`bk-ci`), you can grant
`rbitcoin-org/libsecp521r1` access to the **same** GCP project, WIF pool, and
service accounts (or a dedicated `gha` SA inside `libbkcurves-ci`) so both repos
share the same credits, quota, and cached Debian CI images:

```bash
export PROJECT_ID="libbkcurves-ci"
export REPO="rbitcoin-org/libsecp521r1"
export PROJECT_NUM="$(gcloud projects describe "$PROJECT_ID" --format='value(projectNumber)')"
export GHA_SA="github-actions@${PROJECT_ID}.iam.gserviceaccount.com"   # your existing GHA SA
export VM_SA="ci-runner-vm@${PROJECT_ID}.iam.gserviceaccount.com"      # your existing VM SA

# Allow trusted runs from rbitcoin-org/libsecp521r1 to impersonate GHA_SA via existing WIF pool
# (adjust pool/provider names if yours differ from libbkcurves-ci)
gcloud iam service-accounts add-iam-policy-binding "$GHA_SA" \
  --project="$PROJECT_ID" \
  --role="roles/iam.workloadIdentityUser" \
  --member="principalSet://iam.googleapis.com/projects/${PROJECT_NUM}/locations/global/workloadIdentityPools/github/attribute.repository/${REPO}"
```

> **Note:** Check the existing WIF provider's `--attribute-condition` in
> `libbkcurves-ci` (`gcloud iam workload-identity-pools providers describe ...`)
> and ensure it permits `assertion.repository_owner == 'rbitcoin-org'` (not only
> `rbitcoin-org/libbkcurves`).

---

## 2. Option B: Dedicated GCP Project (`libsecp521r1-ci`) + $40/mo Budget

```bash
export PROJECT_ID="libsecp521r1-ci"
export BILLING_ACCOUNT="<YOUR_BILLING_ACCOUNT_ID>"   # gcloud billing accounts list
export REPO="rbitcoin-org/libsecp521r1"
export REGION="us-central1"

gcloud projects create "$PROJECT_ID" --name="libsecp521r1 CI"
gcloud billing projects link "$PROJECT_ID" --billing-account="$BILLING_ACCOUNT"
gcloud services enable compute.googleapis.com iam.googleapis.com \
  iamcredentials.googleapis.com artifactregistry.googleapis.com \
  billingbudgets.googleapis.com --project="$PROJECT_ID"

# Create $40/month budget alert (50%, 80%, 100%)
gcloud billing budgets create \
  --billing-account="$BILLING_ACCOUNT" \
  --display-name="libsecp521r1-ci 40 USD/mo cap" \
  --budget-amount=40USD \
  --filter-projects="projects/${PROJECT_ID}" \
  --threshold-rule=percent=0.5 \
  --threshold-rule=percent=0.8 \
  --threshold-rule=percent=1.0

# Create Artifact Registry repository for cached Debian CI Docker images
gcloud artifacts repositories create p521-ci \
  --project="$PROJECT_ID" --repository-format=docker --location="$REGION"

# Create Service Accounts (GHA provisioner + Spot VM runtime)
export PROJECT_NUM="$(gcloud projects describe "$PROJECT_ID" --format='value(projectNumber)')"
export GHA_SA="github-actions@${PROJECT_ID}.iam.gserviceaccount.com"
export VM_SA="ci-runner-vm@${PROJECT_ID}.iam.gserviceaccount.com"

gcloud iam service-accounts create github-actions --project="$PROJECT_ID"
gcloud iam service-accounts create ci-runner-vm   --project="$PROJECT_ID"

gcloud projects add-iam-policy-binding "$PROJECT_ID" \
  --member="serviceAccount:${GHA_SA}" --role="roles/compute.instanceAdmin.v1"
gcloud iam service-accounts add-iam-policy-binding "$VM_SA" \
  --project="$PROJECT_ID" --member="serviceAccount:${GHA_SA}" --role="roles/iam.serviceAccountUser"
gcloud projects add-iam-policy-binding "$PROJECT_ID" \
  --member="serviceAccount:${VM_SA}" --role="roles/artifactregistry.reader"

# Create Workload Identity Pool & OIDC Provider
gcloud iam workload-identity-pools create github \
  --project="$PROJECT_ID" --location=global --display-name="GitHub Actions"

gcloud iam workload-identity-pools providers create-oidc github-oidc \
  --project="$PROJECT_ID" --location=global --workload-identity-pool=github \
  --issuer-uri="https://token.actions.githubusercontent.com" \
  --attribute-mapping="google.subject=assertion.sub,attribute.repository=assertion.repository,attribute.repository_owner=assertion.repository_owner,attribute.event_name=assertion.event_name" \
  --attribute-condition="assertion.repository == 'rbitcoin-org/libsecp521r1'"

gcloud iam service-accounts add-iam-policy-binding "$GHA_SA" \
  --project="$PROJECT_ID" --role="roles/iam.workloadIdentityUser" \
  --member="principalSet://iam.googleapis.com/projects/${PROJECT_NUM}/locations/global/workloadIdentityPools/github/attribute.repository/${REPO}"

# Cache Debian CI images into Artifact Registry (run once)
python3 p521/ci/gcp_ci.py build-image --arch both --project "$PROJECT_ID" --region "$REGION" --ar-repo p521-ci
```

---

## 3. GitHub Repository Secret & Variables (`rbitcoin-org/libsecp521r1`)

These exact names are read by `.github/workflows/ci.yml`:

- Secret: **`GCP_RUNNER_REG_TOKEN`** — Fine-grained PAT with **Administration:
  Read and write** scoped ONLY to `rbitcoin-org/libsecp521r1` (so ephemeral Spot
  VMs can register/deregister as self-hosted runners).
- Required variables:
  - **`GCP_PROJECT_ID`**
  - **`GCP_WIF_PROVIDER`**
  - **`GCP_SERVICE_ACCOUNT`** (`GHA_SA`)
  - **`GCP_VM_SERVICE_ACCOUNT`** (`VM_SA`)
- Optional overrides (defaults shown):
  - `GCP_REGION` (`us-central1`)
  - `GCP_AR_REPO` (`p521-ci` — set to `bk-ci` if reusing `libbkcurves-ci`'s cached images!)
  - `GCP_X64_MACHINE_TYPE` (`n2-highcpu-48`), `GCP_X64_WORKERS` (`24`)
  - `GCP_ARM64_MACHINE_TYPE` (`t2a-standard-8`), `GCP_ARM64_WORKERS` (`6`)
  - `GCP_VG_MACHINE_TYPE` (`c3-highcpu-8`), `GCP_MAX_MINUTES` (`90`)

```bash
export REPO="rbitcoin-org/libsecp521r1"
export PROJECT_ID="libbkcurves-ci"   # or libsecp521r1-ci
export PROJECT_NUM="$(gcloud projects describe "$PROJECT_ID" --format='value(projectNumber)')"

gh variable set GCP_PROJECT_ID          --repo "$REPO" --body "$PROJECT_ID"
gh variable set GCP_WIF_PROVIDER        --repo "$REPO" \
  --body "projects/${PROJECT_NUM}/locations/global/workloadIdentityPools/github/providers/github-oidc"
gh variable set GCP_SERVICE_ACCOUNT     --repo "$REPO" --body "github-actions@${PROJECT_ID}.iam.gserviceaccount.com"
gh variable set GCP_VM_SERVICE_ACCOUNT  --repo "$REPO" --body "ci-runner-vm@${PROJECT_ID}.iam.gserviceaccount.com"
gh variable set GCP_REGION              --repo "$REPO" --body "us-central1"
# If reusing libbkcurves-ci's Artifact Registry cache:
gh variable set GCP_AR_REPO             --repo "$REPO" --body "bk-ci"

# Paste your fine-grained PAT (Administration: R/W on rbitcoin-org/libsecp521r1):
gh secret set GCP_RUNNER_REG_TOKEN      --repo "$REPO"
```

---

## 4. Recommended Branch Protection & Fork-PR Settings

```bash
# Protect master (require PR review, no force pushes, no deletions)
gh api -X PUT "repos/rbitcoin-org/libsecp521r1/branches/master/protection" \
  --input - <<'JSON'
{
  "required_status_checks": null,
  "enforce_admins": false,
  "required_pull_request_reviews": {
    "required_approving_review_count": 1,
    "dismiss_stale_reviews": true
  },
  "restrictions": null,
  "allow_force_pushes": false,
  "allow_deletions": false
}
JSON
```

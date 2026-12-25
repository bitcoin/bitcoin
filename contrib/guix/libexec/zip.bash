# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.
# shellcheck shell=bash

# Package the Windows distribution from a single tree with known Unix modes.
zip_windows() (
    set -o pipefail
    : "${DISTNAME:?}" "${HOST:?}" "${OUTDIR:?}" "${SOURCE_DATE_EPOCH:?}"
    umask 0022
    unset ZIP ZIPOPT TAR_OPTIONS

    local outdir stage output=
    outdir=$(realpath -e -- "$OUTDIR") || exit 1
    stage=$(mktemp -d --tmpdir="${WINDOWS_STAGING:-${TMPDIR:-/tmp}}") || exit 1
    [[ "$stage" == /* ]] || stage="$PWD/$stage"
    trap 'rm -rf -- "$stage" "$output"' EXIT

    # A setgid parent propagates its group bit to newly created directories.
    # Some Windows mounts report 0777 even when chmod returns success.
    if ! chmod g-s -- "$stage" || [[ $(stat -c %a "$stage") != 700 ]]; then
        echo "The temporary directory inside the build container must support Unix permissions." >&2
        exit 1
    fi

    # Info-ZIP updates an existing ZIP in place. Start with new output files
    # on the destination filesystem and publish them only on success.
    output=$(mktemp -d -- "$outdir/.windows.XXXXXXXX") || exit 1
    cp -r --reflink=auto --no-preserve=mode -- "$DISTNAME" "$stage/" || exit 1
    cd "$stage" || exit 1
    # rpcauth.py is the only executable script installed in the distribution.
    chmod 755 -- "$DISTNAME/share/rpcauth/rpcauth.py" || exit 1
    find "$DISTNAME" -print0 \
        | xargs -0r touch --no-dereference --date="@$SOURCE_DATE_EPOCH" || exit 1

    zip_files() {
        local archive="$output/$DISTNAME-${HOST//x86_64-w64-mingw32/win64}$1.zip"
        shift
        find "$DISTNAME" "$@" | LC_ALL=C.UTF-8 sort | TZ=UTC zip -X@ "$archive" || exit 1
    }

    case "$1" in
        unsigned)
            find "$DISTNAME" -type f \( -name '*.exe' -o -name '*.dbg' \) -exec chmod 755 -- {} + || exit 1
            zip_files -unsigned -not -name '*.dbg'
            zip_files -debug -name '*.dbg'

            # Reuse the normalized files for signing. The NSIS installer is
            # a regular file, unlike the binaries in bin/ and libexec/.
            find "$DISTNAME" -name '*.dbg' -delete || exit 1
            cp -r --reflink=auto --no-preserve=mode -- "${DISTSRC:?}/contrib/windeploy" . || exit 1
            chmod 755 -- windeploy/detached-sig-create.sh || exit 1
            mkdir windeploy/unsigned || exit 1
            mv -- "$DISTNAME" windeploy/unsigned/ || exit 1
            cp --reflink=auto --no-preserve=mode -- "$outdir/$DISTNAME-win64-setup-unsigned.exe" windeploy/unsigned/ || exit 1
            cd windeploy || exit 1
            find . -print0 | LC_ALL=C.UTF-8 sort -z \
                | tar --create --no-recursion --owner=0 --group=0 --numeric-owner \
                    --mtime="@$SOURCE_DATE_EPOCH" --null --files-from=- \
                | gzip -9n > "$output/$DISTNAME-win64-codesigning.tar.gz" || exit 1
            ;;
        codesigned)
            # osslsigncode creates fresh executables with mode 0644.
            zip_files ""
            ;;
        *) exit 1 ;;
    esac

    mv -f -- "$output"/* "$outdir/" || exit 1
)

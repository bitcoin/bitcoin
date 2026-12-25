#!/usr/bin/env bash
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.

# Exercise the Windows archives without building binaries or signing them.
export LC_ALL=C.UTF-8
set -o errexit -o pipefail
export TZ=UTC
unset ZIP ZIPOPT TAR_OPTIONS
umask 0022
# shellcheck source=../libexec/zip.bash
source "$(dirname "${BASH_SOURCE[0]}")/../libexec/zip.bash"

if ! stat -c %a . >/dev/null 2>&1 || ! tar --version | grep -q 'GNU tar'; then
    echo "This test requires GNU coreutils and GNU tar on PATH." >&2
    exit 1
fi

tmp=$(mktemp -d)
[[ "$tmp" == /* ]] || tmp="$PWD/$tmp"
trap 'rm -rf -- "$tmp"' EXIT
chmod g-s -- "$tmp"
cd "$tmp"

HOST=x86_64-w64-mingw32
DISTNAME=bitcoin
SOURCE_DATE_EPOCH=1700000000
DISTSRC="$PWD"
OUTDIR=out
mkdir -p bitcoin/bin bitcoin/libexec bitcoin/share/rpcauth contrib/windeploy out scratch
echo program > bitcoin/bin/tool.exe
echo symbols > bitcoin/libexec/test.exe.dbg
echo script > bitcoin/share/rpcauth/rpcauth.py
printf '%1024s\n' data > bitcoin/readme.txt
echo installer > out/bitcoin-win64-setup-unsigned.exe
echo sign > contrib/windeploy/detached-sig-create.sh
echo certificate > contrib/windeploy/win-codesign.cert
chmod 755 bitcoin/bin/tool.exe bitcoin/libexec/test.exe.dbg bitcoin/share/rpcauth/rpcauth.py contrib/windeploy/detached-sig-create.sh
find bitcoin -exec touch --date="@$SOURCE_DATE_EPOCH" {} +

# Reference archives from a normal Unix installation.
zip_bin=$(type -P zip)
members=(bitcoin bitcoin/bin bitcoin/bin/tool.exe bitcoin/libexec bitcoin/readme.txt
         bitcoin/share bitcoin/share/rpcauth bitcoin/share/rpcauth/rpcauth.py)
"$zip_bin" -qX unsigned.zip "${members[@]}"
"$zip_bin" -qX debug.zip bitcoin/libexec/test.exe.dbg
cp -r contrib/windeploy reference
mkdir reference/unsigned
cp -r bitcoin out/*.exe reference/unsigned/
rm reference/unsigned/bitcoin/libexec/test.exe.dbg
(
    cd reference
    find . -print0 | sort -z \
        | tar --create --no-recursion --mode='u+rw,go+r-w,a+X' --owner=0 --group=0 \
            --numeric-owner --mtime="@$SOURCE_DATE_EPOCH" --null --files-from=- \
        | gzip -9n > ../reference.tar.gz
)
chmod 644 bitcoin/bin/tool.exe
"$zip_bin" -qX final.zip "${members[@]}"

# A stale member must disappear when packaging into an existing output directory.
"$zip_bin" -qX out/bitcoin-win64-unsigned.zip final.zip
chmod -R 777 bitcoin contrib/windeploy out/*.exe
chmod 400 bitcoin/readme.txt
chmod g+s scratch
export TMPDIR=scratch TZ=UTC+7 ZIP=-0 ZIPOPT=-0
unset WINDOWS_STAGING
umask 0077
# The container's temporary directory need not hold the installation.
WINDOWS_STAGING="$PWD/scratch" TMPDIR="$PWD/absent" zip_windows unsigned
cmp unsigned.zip out/bitcoin-win64-unsigned.zip
cmp debug.zip out/bitcoin-win64-debug.zip
cmp reference.tar.gz out/bitcoin-win64-codesigning.tar.gz
test "$(stat -c %a bitcoin/readme.txt)" = 400

# The codesigning input omits debug files.
rm bitcoin/libexec/test.exe.dbg
zip_windows codesigned
cmp final.zip out/bitcoin-win64.zip

# A conditional call suppresses errexit. Stop at the first failed ZIP.
zip() {
    cat >/dev/null
    echo "${2##*/}" >> "$tmp/calls"
    echo partial > "$2"
    [[ "$2" != *-unsigned.zip ]]
}
if zip_windows unsigned; then
    echo "The failure creating the unsigned ZIP was lost." >&2
    exit 1
fi
test "$(<calls)" = bitcoin-win64-unsigned.zip
cmp unsigned.zip out/bitcoin-win64-unsigned.zip
test -z "$(find scratch -mindepth 1 -print -quit)"
test -z "$(find out -name '.windows.*' -print -quit)"

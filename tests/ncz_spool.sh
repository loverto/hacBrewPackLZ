#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/ncz-spool.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
link=-Wl,--gc-sections
if [[ $(uname) == Darwin ]]; then link=-Wl,-dead_strip; fi
"${CXX:-c++}" -std=c++17 -O1 -pthread -ffunction-sections -fdata-sections "$link" \
    tests/ncz_spool.cpp switch/host/host_sys.cpp switch/core/{common,ncz,zstd,source}.cpp -o "$tmp/test"
mkdir "$tmp/files"
cd "$tmp/files"
HBP_TEST_REWINDS_BEFORE_KEEPING=0 "$tmp/test"
echo "PASS: rewind preserved the existing spool and cleaned up only the new file"

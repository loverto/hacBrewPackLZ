#!/usr/bin/env bash
# Prepare a private copy of the engine for either the service or its host tests.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
cd "${1:?pass an empty build directory}"
shopt -s nullglob dotglob
contents=(*)
if (( ${#contents[@]} )); then
    echo "The service needs an empty build directory." >&2
    exit 1
fi
mkdir -p switch/third_party/libusbhsfs store-service
cp -R "$root"/switch/{app,core,nx} switch/
cp -R "$root"/switch/third_party/qrcodegen switch/third_party/
usb=switch/third_party/libusbhsfs
cp -R "$root/$usb"/{include,source} "$usb/"
# This is a source snapshot. Skip the vendor's optional git revision lookup.
sed '/^LIB_BRANCH[[:space:]]*:=/,/^endif$/c\
LIB_REV := source' "$root/$usb/Makefile" >"$usb/Makefile"
cp "$root"/store-service/*.{cpp,h} "$root"/store-service/service.json store-service/
GIT_CEILING_DIRECTORIES="$(dirname "$PWD")" git apply --no-index "$root/store-service/engine.patch"

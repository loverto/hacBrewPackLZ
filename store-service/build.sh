#!/usr/bin/env bash
# A clean, out-of-tree build. The checkout can be mounted read-only.
set -euo pipefail
dir=$(cd "$(dirname "$0")" && pwd)
work=${1:?pass an empty build directory}
: "${DEVKITPRO:?use a devkitA64 environment}"
export PATH="$DEVKITPRO/devkitA64/bin:$PATH"
export LC_ALL=C
# Stabilize the app_built.cpp stamp inherited from the standalone engine.
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1797059350}
bash "$dir/stage.sh" "$work"
cd "$work"
mkdir -p switch/build store-service/obj
make -j3 -C switch/third_party/libusbhsfs BUILD_TYPE=GPL release
make -j3 -C switch -f "$dir/Makefile"
elf2nso store-service/service.elf main
npdmtool store-service/service.json main.npdm
python3 "$dir/pack.py"
sha256sum main.npdm main exefs.nsp

#!/usr/bin/env bash
# Offline Linux/x86-64 tests. Only synthetic input and temporary storage.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
tests="$root/store-service/tests"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 "$root/tools/generate_switch_i18n.py" --check
bash "$root/tests/ncz_spool.sh"
bash "$root/store-service/stage.sh" "$tmp"
cd "$tmp"

flags=(-std=c++17 -pthread -O1 -iquote . -Istore-service -Iswitch -Iswitch/core -I"$tests")
check=(-fsanitize=undefined -fno-sanitize-recover=all)
g++ "${flags[@]}" "${check[@]}" "$tests/protocol.cpp" -o protocol
timeout 30 ./protocol
g++ "${flags[@]}" "${check[@]}" "$tests/arena_test.cpp" store-service/arena.cpp -o arena
timeout 30 ./arena
g++ "${flags[@]}" "$root/switch/tests/update_handoff.cpp" -o handoff
./handoff
g++ "${flags[@]}" "$root/switch/tests/ui_i18n.cpp" switch/app/ui_i18n.cpp -o test-locale
./test-locale
echo "PASS transfer arena, update handoff and interface languages"

# Keep the host adjustments in this disposable copy. Use the x86 compiler's
# AES target flags, and give the mock writer the service's explicit cleanup
# semantics (no second implicit deletion when a cleanup fails).
mkdir switch/host
cp "$root"/switch/host/{host_sys.cpp,sim_console.cpp,sim_console.h} switch/host/
sed -i 's/^#define AES_TARGET AES_TARGET$/#define AES_TARGET/' switch/core/crypto.cpp
sed -i '/^    ~SimWriter() override {$/,/^    }$/c\    ~SimWriter() override = default;' switch/host/sim_console.cpp
grep -Fq '~SimWriter() override = default;' switch/host/sim_console.cpp
flags+=(-maes -msse4.1 -ffunction-sections -fdata-sections)
g++ "${flags[@]}" -c switch/host/host_sys.cpp switch/core/{crypto,common,nca,lz4,remote,ncaout}.cpp

# Exercise the actual adapter methods with an in-memory NCM and trace sink.
sed -n '/^class AlignedWriter :/,/^};/p' switch/core/console.cpp >aligned.inc
sed -n '/^class NxWriter :/,/^};/p' switch/nx/nx_console.cpp |
    sed -n '/^    void write(i64 offset,/,/^    }/p' >write.inc
grep -Fq 'meter_server::wrote(n);' write.inc
sed -n '/^class App::Sink : /,/^};/p' switch/app/app.cpp |
    sed -n '/^    void progress(/,/^    }/p' | grep 'meter_server::progress(' >progress.inc
test "$(wc -l <progress.inc)" -eq 1
g++ "${flags[@]}" -Wl,--gc-sections "$tests/flow.cpp" ./*.o -o flow
timeout 60 ./flow

g++ "${flags[@]}" -Wl,--gc-sections "$tests/test-transaction.cpp" ./*.o \
    switch/core/{source,zstd,ncz,nacp,title,build,cardcheck}.cpp switch/host/sim_console.cpp -o transaction
mkdir card
cd card
timeout 30 ../transaction

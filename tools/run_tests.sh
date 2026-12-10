#!/bin/sh
# Host checks: engine render, per-drum transients, UI screens, flash/MIDI glue
# (all under ASan/UBSan), plus a type-check of the assembled device tree.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
SAN="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined"
gcc $SAN -o build/render_demo host/render_demo.c engine/vs_engine.c -lm
gcc $SAN -o build/solo_hits host/solo_hits.c engine/vs_engine.c -lm
gcc $SAN -o build/screens host/screens.c engine/vs_engine.c ui/vs_ui.c ui/vs_gfx.c -lm
./build/render_demo build/demo.wav 24
gcc $SAN -o build/stop_test host/stop_test.c engine/vs_engine.c -lm && ./build/stop_test
gcc $SAN -o build/long_kick host/long_kick.c engine/vs_engine.c -lm && ./build/long_kick
./build/solo_hits build
./build/screens
# Golden checksums of every output sample: any change to the sound shows up here.
# (Envelopes run at control rate and the reverb at half rate since the CPU work;
# tools/ab_diff.py compares renders when a change to the sound is intended.)
gcc $SAN -o build/bench host/bench.c host/bench_core.c engine/vs_engine.c -lm
for want in "0 1 c82650dd" "1 1 db59d3ff" "2 1 49a5e55b" "3 1 4c079c88" "3 2 f1220cfa"; do
  set -- $want
  got=$(./build/bench $1 $2 | awk '{print $3}')
  [ "$got" = "$3" ] || { echo "bench scenario $1 scale $2: checksum $got, want $3"; exit 1; }
done
T=build/fm1-velvet-static
[ -d "$T" ] || tools/assemble_firmware.sh "$T"
gcc $SAN -DFM1_HOST_TEST -Wno-unused-function -I$T/sdk/include -I$T/app/synth -I$T/sdk/config \
    -I$T/app -I$T/app/board -o build/flash_test host/flash_test.c engine/vs_engine.c ui/vs_ui.c ui/vs_gfx.c -lm
./build/flash_test
# Device sources against the SDK headers (syntax/type only; the real compiler is JieLi's)
RD=$(clang -print-resource-dir)/include
for f in app/screen.c app/velvet/vs_engine.c app/velvet/vs_gfx.c app/board/audio.c app/midi_router.c; do
  clang --target=armv7m-none-eabi -fsyntax-only -nostdinc -isystem "$RD" -ffreestanding -D__GCC_PI32V2__ \
    -fms-extensions -Wall -Wextra -Wno-unused-parameter -Wno-unknown-attributes -Wno-ignored-attributes \
    -I$T/sdk/include -I$T/sdk/include/libc -I$T/app/synth -I$T/sdk/config -I$T/app -I$T/app/board "$T/$f"
done
echo "all host checks passed"

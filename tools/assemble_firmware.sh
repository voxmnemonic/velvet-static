#!/bin/sh
# Assemble a buildable FM-1 firmware tree: M-VAVE's fm1_open (pinned) with the
# Velvet Static engine, UI and device glue dropped in.
#
#   tools/assemble_firmware.sh [output-dir]
#
# Then build that tree with M-VAVE's documented toolchain (Windows, JieLi
# 2.5.3): sdk/Build.ps1 -FirmwareOnly -Toolchain C:\JL\pi32
# or in CI with the community workflow (see README.md).
set -eu
HERE=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:-"$HERE/build/fm1-velvet-static"}
VARIANT=${2:-normal}        # diagnostics: noaudio (silent), fullram (silent, buffers kept), lowmem (8 KB delay)
FM1_OPEN_URL=https://github.com/m-vave/fm1_open.git
FM1_OPEN_COMMIT=4c7496d   # "Fix Quick Edit display and support JieLi 2.5.3" (V14)
# python3 on Linux/macOS; plain "python" on Windows runners
PY=${PYTHON:-$(command -v python3 || command -v python)}
GIT_CLONE_FLAGS="-c core.autocrlf=false"

rm -rf "$OUT"
git $GIT_CLONE_FLAGS clone --quiet "$FM1_OPEN_URL" "$OUT"
git -C "$OUT" checkout --quiet "$FM1_OPEN_COMMIT"

# 1. Engine + UI sources (shared with the host tests and the browser preview)
mkdir -p "$OUT/app/velvet"
cp "$HERE"/engine/vs_engine.c "$HERE"/engine/vs_engine.h "$HERE"/engine/vs_tables.h "$OUT/app/velvet/"
cp "$HERE"/ui/vs_gfx.c "$HERE"/ui/vs_gfx.h "$HERE"/ui/vs_ui.h "$OUT/app/velvet/"
# The panel UI runs only in the control loop, so it is compiled inside
# app/screen.c, the unit Build.ps1 builds with -Oz (size) instead of -O2.
# A non-.c name keeps Build.ps1 from also compiling it on its own.
cp "$HERE"/ui/vs_ui.c "$OUT/app/velvet/vs_ui_unit.h"
sed -i 's|#include "../engine/vs_engine.h"|#include "vs_engine.h"|' "$OUT/app/velvet/vs_ui_unit.h"
if [ "$VARIANT" = noaudio ]; then
  echo '#define VS_NO_AUDIO 1' > "$OUT/app/velvet/vs_config.h"
elif [ "$VARIANT" = fullram ]; then
  printf '#define VS_NO_AUDIO 1\n#define VS_KEEP_RAM 1\n' > "$OUT/app/velvet/vs_config.h"
elif [ "$VARIANT" = lowmem ]; then
  echo '#define VS_LOWMEM 1' > "$OUT/app/velvet/vs_config.h"
else
  echo '/* default build */' > "$OUT/app/velvet/vs_config.h"
fi

# 2. Device glue replaces the stock screen (keeps its -fno-lto entry-unit flags)
cp "$HERE/firmware/screen.c" "$OUT/app/screen.c"
printf '\n/* Panel UI, compiled here for -Oz (see assemble_firmware.sh) */\n#include "velvet/vs_ui_unit.h"\n' >> "$OUT/app/screen.c"

# 3. Audio: render Velvet Static instead of the stock instrument
"$PY" - "$OUT" <<'PY'
import sys, pathlib
root = pathlib.Path(sys.argv[1])

def patch(rel, pairs):
    p = root / rel
    s = p.read_text(encoding='utf-8')
    for old, new in pairs:
        if old not in s:
            sys.exit(f"patch failed: {rel}: {old!r} not found (fm1_open changed?)")
        s = s.replace(old, new, 1)
    p.write_text(s, encoding='utf-8', newline='')

patch("app/board/audio.c", [
    ('#include "audio_output.h"\n', '#include "audio_output.h"\n#include "velvet/vs_engine.h"\n'
     'volatile unsigned vs_stock_engine;   /* never set: keeps fm1_engine_render linked */\n'),
    ("    /* The library renders the instrument; APP mixes external audio. */\n"
     "    if (fm1_engine_render(rendered, FM1_BLOCK_FRAMES) != 0) {\n"
     "        ++statistics.overruns;\n"
     "        return;\n"
     "    }\n",
     "    /* Velvet Static renders the instrument; APP mixes external audio.\n"
     "     * The stock engine stays linked (Build.ps1 requires it in SRAM) but\n"
     "     * never runs: vs_stock_engine is always 0. */\n"
     "    if (vs_stock_engine) { if (fm1_engine_render(rendered, FM1_BLOCK_FRAMES) != 0) return; }\n"
     "    else vs_render(rendered, FM1_BLOCK_FRAMES);\n"),
])
patch("app/midi_router.c", [
    ("void fm1_app_midi_received(unsigned source, const uint8_t *m, size_t n)\n{",
     "void vs_device_midi(const uint8_t *m, size_t n);\n"
     "void fm1_app_midi_received(unsigned source, const uint8_t *m, size_t n)\n{"),
    ("    (void)fm1_midi_post(m, n);\n", "    vs_device_midi(m, n);\n"),
])
patch("app/version.h", [
    ('#define FM1_RELEASE_VERSION "V14"', '#define FM1_RELEASE_VERSION "V01"'),  # Build.ps1 accepts V01..V999
])
print("patched audio.c, midi_router.c, version.h")
PY

echo "assembled: $OUT"

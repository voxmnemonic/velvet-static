#!/bin/sh
# Build the browser preview: same engine + UI sources, compiled to wasm32,
# inlined into one HTML file.
set -e
cd "$(dirname "$0")/.."
mkdir -p build
clang --target=wasm32 -O2 -nostdlib -ffreestanding -mbulk-memory -DFM1_BLOCK_WORDS_WEB=256 \
  -fvisibility=hidden -Wl,--no-entry -Wl,--export-dynamic -Wl,--initial-memory=4194304 \
  -Wl,-z,stack-size=131072 -o build/velvet.wasm \
  web/vs_wasm.c engine/vs_engine.c ui/vs_ui.c ui/vs_gfx.c
python3 - <<'PY'
import base64
b = base64.b64encode(open('build/velvet.wasm','rb').read()).decode()
html = open('web/preview.html').read().replace('__WASM_B64__', b)
open('build/velvet-static-preview.html','w').write(html)
print('build/velvet-static-preview.html', len(html), 'bytes')
PY

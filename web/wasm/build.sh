#!/bin/sh
# Build qrscan.wasm with clang + WASI libc (Ubuntu 24.04:
#   apt-get install clang lld wasi-libc libc++-18-dev-wasm32 libclang-rt-18-dev-wasm32)
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${1:-"$ROOT/web/public/qrscan.wasm"}
mkdir -p "$(dirname "$OUT")"
${CXX:-clang++} --target=wasm32-wasi -O3 -std=c++17 -fno-exceptions -msimd128 -mbulk-memory \
  -mexec-model=reactor -I"$ROOT/include" -I"$ROOT/src" \
  "$ROOT"/src/*.cpp "$ROOT/web/wasm/qrscan_wasm.cpp" \
  -Wl,--strip-all -Wl,--gc-sections -o "$OUT"
echo "wrote $OUT ($(wc -c < "$OUT") bytes)"

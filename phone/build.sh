#!/bin/sh
# REEL-1 phone mode, step 1: app/dsp/engine.c (unchanged) as WebAssembly -> phone/poc/engine.wasm
#   phone/build.sh [minutes]        (the reel's length, mono 44.1 kHz; default 3)
# clang + wasm-ld in Docker (phone/Dockerfile: docker build --platform linux/amd64 -t reel1-wasm phone)
set -e
cd "$(dirname "$0")/.."
MIN=${1:-3}
N=$((MIN * 60 * 44100))
docker run --rm --platform linux/amd64 -v "$PWD":/w -w /w reel1-wasm \
  clang --target=wasm32 -O2 -ffast-math -nostdlib -fno-builtin-memset -DREEL_N=${N}u -DPLAT_HOST \
    -Ibase/include -Wall -Wno-unused-function \
    -Wl,--no-entry -Wl,--export-dynamic -Wl,-z,stack-size=262144 -Wl,--strip-all \
    -o phone/poc/engine.wasm phone/wasm/eng_wasm.c app/dsp/engine.c
ls -la phone/poc/engine.wasm

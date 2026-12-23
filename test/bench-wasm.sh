#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# The core's speed as wasm in node: test/bench-wasm.sh BINARY [emcc flags]
set -e
cd "$(dirname "$0")/.."
bin=$1; shift
podman run --rm -v "$PWD:/src" -w /src docker.io/emscripten/emsdk:4.0.10 emcc -std=gnu11 -O3 -Iemu \
    test/cputest.c emu/cpu.c emu/decode.c emu/fpu.c -ffp-contract=off -sNODERAWFS -sALLOW_MEMORY_GROWTH "$@" -o build/cputest.js
bash -c "time node build/cputest.js $bin" 2>&1 >/dev/null | grep -E 'M/s|user|s$'

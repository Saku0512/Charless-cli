#!/bin/sh
set -eu
mkdir -p static
"${ZIG:-zig}" cc -target wasm32-wasi -mexec-model=reactor -std=c11 -Oz \
    -Wall -Wextra -Werror -Wl,--strip-all -Wl,--max-memory=134217728 \
    -I../src bridge.c ../src/tokenizer.c ../src/vm.c -o src/lib/charless.wasm
# Vite fingerprints the imported module. Keep the old URL for already-open tabs.
cp src/lib/charless.wasm static/charless.wasm

#!/bin/sh
set -eu
mkdir -p static
"${ZIG:-zig}" cc -target wasm32-wasi -mexec-model=reactor -std=c11 -Oz \
    -Wall -Wextra -Werror -Wl,--strip-all -Wl,--max-memory=134217728 \
    -I../src bridge.c ../src/tokenizer.c ../src/vm.c -o static/charless.wasm

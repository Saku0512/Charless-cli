#!/usr/bin/env bash
# Build the same CLI as the installer without downloading an assembler.
set -euo pipefail
[[ $# == 1 ]]
output=$1
# Preserve the caller's working directory for a relative output path.
case $output in /*) ;; *) output=$PWD/$output ;; esac
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
bash scripts/version.sh --header > "$tmp/cli-version.h"
sh runtime/build.sh "$tmp/win_integer.inc" -DCHARLESS_PE64
cc=${WINCC:-x86_64-w64-mingw32-gcc}
"$cc" -std=c11 -Wall -Wextra -municode -Os -s -static -Wl,--no-insert-timestamp \
    -I"$tmp" -DCHARLESS_PE64 -D__USE_MINGW_ANSI_STDIO=1 \
    -o "$output" windows/compiler.c src/{tokenizer,vm,run,repl,trace,format,utils}.c \
    src/codegen/*.c -ladvapi32 -lntdll

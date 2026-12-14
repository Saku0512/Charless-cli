#!/bin/sh
# Both compiler builds run on Linux x86-64. Resolve the helper's internal
# references at build time, leaving the target CRT calls indirect.
set -eu
out=$1
shift
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
gcc -std=c11 -Wall -Wextra -Os -ffreestanding -fPIC -mno-red-zone \
    -fno-stack-protector -fno-asynchronous-unwind-tables -fno-jump-tables \
    "$@" -c runtime/integer.c -o "$tmp/integer.o"
ld -T runtime/integer.ld -o "$tmp/integer.elf" "$tmp/integer.o"
objcopy -O binary --only-section=.text "$tmp/integer.elf" "$tmp/integer.bin"
test -s "$tmp/integer.bin"
od -An -v -tu1 "$tmp/integer.bin" > "$tmp/bytes"
awk '{for(i=1;i<=NF;i++) printf "%s,", $i; print ""}' "$tmp/bytes" > "$tmp/header"
cp "$tmp/header" "$out"

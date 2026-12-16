#!/bin/sh
set -eu
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
ln -s "$root/63" ./63

# The C runner creates fixed names. Run it entirely outside the source tree.
"$root/tests/test_codegen_runner" --isolated

mkdir tmp
export TMPDIR="$PWD/tmp"
printf '000200' > 001.63
printf '# handwritten\n' > original
cp original 001.s
./63 001.63
cmp original 001.s
./63 -s 001.63 -o 'my file.s'
cmp original 001.s
./63 'my file.s' -o program
./program

printf '5009901200' > bad.63
cp original bad.s
if ./63 bad.63 2>err; then exit 1; fi
cmp original bad.s
if ./63 -s bad.63 -o 001.s 2>err; then exit 1; fi
cmp original 001.s
if PATH=/nonexistent ./63 001.63 2>err; then exit 1; fi
cmp original 001.s
cp "$root/tests/003.63" 72.63
./63 72.63
output=$(./63.out)
test "$output" = 42

cp 001.63 ./-abc.63
./63 ./-abc.63
./63.out

test -z "$(ls -A tmp)"

# Run the actual clean recipe in a sandbox with user-owned files.
cp original notes.txt
cp original sample.out
make -f "$root/Makefile" clean
cmp original 001.s
cmp original notes.txt
cmp original sample.out
test ! -e 63
echo "All file preservation tests passed!"

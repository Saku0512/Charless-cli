#!/bin/sh
set -eu
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

gcc -std=c11 -O2 -Wall -Wextra "$root/tests/test_heap_runtime.c" -o runtime-test
./runtime-test

run() {
    printf '%s' "$1" > program.63
    "$root/63" program.63 -o program >/dev/null
    printf '%s\n' "${3-}" > input
    ./program < input > actual
    printf '%s\n' "$2" > expected
    cmp expected actual
    "$root/63" run program.63 < input > vm
    cmp actual vm
}

# Check exit status, empty stdout, opcode and one-based byte position.
fault() {
    pre=$3
    printf '%s%s200' "$pre" "$2" > program.63
    "$root/63" program.63 -o program >/dev/null
    status=0
    printf '%s\n' "${4-}" > input
    ./program < input > out 2>err || status=$?
    printf '%s%s%d\n' "$1" "$2" "$((${#pre} + 1))" > expected
    vm_status=0
    "$root/63" run program.63 < input > vm 2>vmerr || vm_status=$?
    test "$vm_status" = 1
    cmp out vm
    cmp err vmerr
    test "$status" = 1 && test ! -s out && cmp expected err || {
        echo "Expected $(cat expected), got status $status" >&2
        cat out err >&2
        exit 1
    }
}

"$root/63" -s "$root/tests/heap.63" >/dev/null
"$root/63" heap.s -o heap >/dev/null
test "$(./heap)" = 42

zero=5002009900200
one=5002009901200
two=5002009902200
p=5112009900200
q=5112009901200
save=5102009900200
alloc="$two 520200 $save"
other="$one 520200 5102009901200"
second="$p $one 600200"
set_second="$second 50020099042200 523200"
free="$p 521200"
grow="$p 5002009903200 522200 $save"
shrink="$p $one 522200 $save"
# Zero initialization, independent blocks, pointer values and arbitrary precision.
run "$alloc $second 524200 020200 $free" 0
run "$alloc $other $p $q 523200 $p 524200 101200 523200 $free $q 524200 020200 $q 521200" \
    '-18446744073709551617' '-18446744073709551617'
run "$alloc $set_second $second 524200 $second $one 523200 $free 020200" 42
run "$alloc $set_second $grow $p $two 600200 524200 020200 $free" 0
run "$alloc $p $two 523200 $set_second $shrink $grow $p 524200 020200 $second 524200 020200 $free" '2
0'
run "$alloc $other $p $one 523200 $grow $p 524200 020200 $q 524200 020200 $free $q 521200" '1
0'
# A heap byte string and a substring from the input buffer.
run "$alloc $p 50020099065200 523200 $p 030200 $free" A
run "102200 $one 600200 030200" b 297298

for op in 520 521 522 523 524; do fault 5002 "$op" ''; done
for op in 522 523; do fault 5002 "$op" "$one"; done
for n in 0 -1 4294967296 18446744073709551617; do fault 5200 520 '101200' "$n"; done
fault 5200 522 "$alloc $p $zero"
fault 5201 521 "$zero"
fault 5201 524 "$one"
fault 5201 524 '101200' -1
# This value would alias the first block if truncated to 64 bits.
fault 5201 524 "$alloc 101200" 18446744078004518912
fault 5202 524 "$alloc $p $two 600200"
fault 5202 523 "$alloc $p $two 600200 $one"
fault 5202 524 "$alloc $shrink $second"
fault 5203 521 "$alloc $free $p"
fault 5203 524 "$alloc $free $other $p"
fault 5203 523 "$alloc $free $p $one"
fault 5203 522 "$alloc $free $p $one"
fault 5203 524 "$alloc $p $two 522200 501200 $p"
fault 5204 521 "$alloc $second"
fault 5204 522 "$alloc $second $two"
fault 5201 030 "$zero"
fault 5203 030 "$alloc $free $p"
fault 5202 030 "$alloc $set_second $second"
fault 5205 030 "$alloc $p 500200990256200 523200 $p"
run "$alloc $p 50020099065200 523200 $p 102200 800200 020200 $free" 1 265
run "102200 $one 600200 102200 800200 020200" 1 '265266 266'
run "102200 $save $p $p 800200 020200 $p 030200 $free" '1
A' 265
fault 5201 800 "$alloc $zero $p "
fault 5202 800 "$alloc $set_second $p $second "
fault 5203 800 "$alloc $free $other $q $p "
fault 5205 800 "$alloc $other $p 500200990256200 523200 $q $p "
echo 'All heap tests passed!'

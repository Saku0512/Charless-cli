#!/bin/sh
set -eu
compiler="$PWD/63"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

# Check the complete byte stream, including leading zeroes and a single LF.
expect_error() {
    expected=$1
    shift
    status=0
    "$@" >stdout 2>stderr || status=$?
    printf '%s\n' "$expected" >expected
    if [ "$status" -ne 1 ] || [ -s stdout ] || ! cmp -s expected stderr; then
        echo "Expected $expected from $*, got status $status" >&2
        cat stdout stderr >&2
        exit 1
    fi
}

source_error() {
    printf '%s' "$2" >bad.63
    expect_error "$1" "$compiler" bad.63
    expect_error "$1" "$compiler" run bad.63
}

runtime_error() {
    printf '%s' "$2" >run.63
    "$compiler" run.63 -o run >/dev/null
    expect_error "$1" ./run
    expect_error "$1" "$compiler" run run.63
}

expect_error 10010000 "$compiler"
expect_error 10020000 "$compiler" a.63 b.63
expect_error 10030000 "$compiler" a.63 -o
expect_error 10630000 "$compiler" old.cless
expect_error 20010000 "$compiler" missing.63
printf '000200' >ok.63
mkdir ok.s
"$compiler" ok.63 >/dev/null
expect_error 20020000 "$compiler" -s ok.63
rmdir ok.s
ln ok.63 alias.63
ln -s ok.63 sym.63
for name in ok.63 ./ok.63 alias.63 sym.63; do
    expect_error 20060000 "$compiler" ok.63 -o "$name"
    expect_error 20060000 "$compiler" -s ok.63 -o "$name"
    test "$(cat ok.63)" = 000200
done
"$compiler" -s ok.63 >/dev/null
expect_error 20060000 "$compiler" ok.s -o ./ok.s
expect_error 10040000 "$compiler" -s ok.s -o result.s
test ! -e result.s
expect_error 20030000 "$compiler" -s ok.63 -o missing/out.s
printf 'invalid assembly' >broken.s
expect_error 70010000 "$compiler" broken.s

source_error 32005004 5009901200
source_error 32000204 020
source_error 320050012 50020099012
source_error 39905107 5102001
source_error 30030003 01200
source_error 39000003 01900200
source_error 300150010 500200990x200
source_error 30020107 0102000
source_error 30010109 01020026
source_error 306351073 "510200990$(printf '%064d' 0)200"
source_error 306470010 7002009909223372036854775808200
source_error 306451110 "511200990$(printf '%063d' 0 | tr 0 9)200"
source_error 39019011 '901200 unclosed'
source_error 39019017 '000200901200'
for op in 500 510 511; do
    source_error "3001${op}10" "${op}200990200"
done
for op in 510 511; do
    source_error "5256${op}10" "${op}200990256200"
done
for op in 700 701 702; do
    source_error "3990${op}7" "${op}20011200000200"
    for address in 1 999; do
        printf '%s' "${op}200990${address}200000200" >jump.63
        expect_error "4700${op}1" "$compiler" -s jump.63
        expect_error "4700${op}1" "$compiler" jump.63
    done
done
source_error 40001231 123200
source_error 32008004 800
source_error 320050013 '900200 x
500'
source_error 30010007 '000200x'

runtime_error 50028001 800200
runtime_error 500280014 5002009901200800200
runtime_error 50025011 501200
runtime_error 500260014 5002009901200600200
runtime_error 660360327 50020099012005002009900200603200
runtime_error 660460427 50020099012005002009900200604200

printf "101200020200" > read.63
"$compiler" read.63 >/dev/null
expect_error 61011011 ./63.out </dev/null
for bad in abc 12x - +; do
    printf '%s' "$bad" | expect_error 61011011 ./63.out
    printf '%s' "$bad" | expect_error 61011011 "$compiler" run read.63
done

echo "All numeric diagnostic tests passed!"

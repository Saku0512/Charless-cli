#!/bin/sh
set -eu
compiler="$PWD/63"
sample="$PWD/tests/eqs.63"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

check() {
    printf '%s' "$1" > input.63
    "$compiler" input.63 >/dev/null
    printf '%b' "$2" | ./63.out >actual
    printf '%b' "$3" >expected
    cmp expected actual
    printf '%b' "$2" | "$compiler" run input.63 >vm
    cmp actual vm
}

"$compiler" -s "$sample" >/dev/null
"$compiler" eqs.s -o eqs >/dev/null
test "$(printf '265 265\n' | ./eqs)" = 1
test "$(printf '265 266\n' | ./eqs)" = 0

check 101200101200600200020200 '2 4\n' '6\n'
check 100200020200100200020200 '297 265\n' '97\n65\n'
check 100200040200 '3101\n' 'e'
check 102200030200102200030200 '265 297298\n' 'A\nab\n'
# Compare distinct allocations, prefixes, a multibyte character and empty strings.
check 102200102200800200020200 '265 265' '1\n'
check 102200102200800200020200 '265 266' '0\n'
check 102200102200800200020200 '265 265266' '0\n'
check 102200102200800200020200 '31953169 31953169' '1\n'
check 102200102200800200020200 '10 10' '1\n'
check 102200102200030200030200 '265 266' 'B\nA\n'
check 101200020200101200020200 '0 -42\n' '0\n-42\n'

check 5002009909223372036854775807200020200 '' '9223372036854775807\n'
check "500200990$(printf '%063d' 7)200020200" '' '7\n'
for id in 0 255; do
    check "50020099076200510200990${id}200511200990${id}200020200" '' '76\n'
done

# Stack depth at a libc call depends on the path taken at runtime.
push=''
print=''
rest=''
for depth in 0 1 2 3; do
    check "${push}100200040200${print}" '297\n' "a$rest"
    check "${push}101200020200${print}" '13\n' "13\n$rest"
    check "${push}102200030200${print}" '297298\n' "ab\n$rest"
    push="${push}5002009907200"
    print="${print}020200"
    rest="${rest}7\n"
done

check 100200040200100200040200100200040200 '265 266 267' 'ABC'
check 102200030200102200030200102200030200 '265 266 267' 'A\nB\nC\n'
check 500200990120070220099033200210200101200020200 '13' '13\n'

printf '101200020200101200020200' > twice.63
"$compiler" twice.63 >/dev/null
status=0
printf '42\n' | ./63.out >actual 2>err || status=$?
test "$status" = 1
printf '42\n' >expected
cmp expected actual
printf '610110113\n' >expected
cmp expected err
echo "All input tests passed!"

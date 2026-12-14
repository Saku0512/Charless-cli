#!/bin/sh
set -eu
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

check_integer() {
    printf '%s' "$1" > program.63
    "$root/63" program.63 -o program >/dev/null
    printf '%s\n' "$2" | ./program > actual
    printf '%s\n' "$3" > expected
    cmp expected actual
    printf '%s\n' "$2" | "$root/63" run program.63 >vm
    cmp actual vm
}

# PUSH, input and arithmetic have no fixed decimal or machine-word limit.
wide=$(printf '%01200d' 0 | tr 0 9)
check_integer "500200990$wide""200020200" '' "$wide"
check_integer '1012005002009901200600200020200' "$wide" "1$(printf '%01200d' 0)"
check_integer '5002009909223372036854775808200020200' '' '9223372036854775808'
check_integer '101200101200602200020200' '-18446744073709551616 18446744073709551616' \
    '-340282366920938463463374607431768211456'
check_integer '101200101200603200020200' '-9223372036854775808 -1' '9223372036854775808'
check_integer '101200101200603200020200' '-340282366920938463463374607431768211457 18446744073709551616' \
    '-18446744073709551616'
check_integer '101200101200604200020200' '-340282366920938463463374607431768211457 18446744073709551616' '-1'
check_integer '101200101200601200020200' '-0000 +00000' '0'
check_integer '101200101200600200020200' "1 -$wide" "-$(printf '%01199d' 0 | tr 0 9)8"
check_integer '101200040200210200' '18446744073709551681' 'A'

# LOAD must keep its own value when STORE subsequently overwrites the variable.
check_integer '1012005102009901200511200990120050020099002005102009901200020200' "$wide" "$wide"
check_integer '511200990255200020200' '' '0'

# 801 has the language's "not equal" convention.
for pair in '801 1' '802 0' '803 1' '804 0' '805 1'; do
    set -- $pair
    check_integer "101200101200$1""200020200" "-$wide -1" "$2"
done

# 2^64 is nonzero even though its low 64 bits vanish. JNZ skips the newline.
check_integer '101200702200990262002102005002009901200020200' '18446744073709551616' '1'

# Two-counter transfer loop, including a zero-iteration path and an assembly round trip.
"$root/63" -s "$root/tests/counters.63" >/dev/null
"$root/63" counters.s -o counters >/dev/null
test "$(printf '18446744073709551615 3\n' | ./counters)" = '18446744073709551618'
test "$(printf '42 0\n' | ./counters)" = 42
test "$(printf '0 10000\n' | ./counters)" = 10000
echo 'All arbitrary-precision tests passed!'

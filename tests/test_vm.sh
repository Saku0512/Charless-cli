#!/bin/sh
set -eu
vm=$1
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

check() {
    printf '%s' "$1" > 'example 1.63'
    printf '%s\n' "$2" | PATH=/nonexistent TMPDIR=/nonexistent "$vm" 72 'example 1.63' >actual
    printf '%b' "$3" >expected
    cmp expected actual
}

error() {
    expected=$1
    shift
    status=0
    "$vm" 72 "$@" >actual 2>err || status=$?
    test "$status" = 1 && test ! -s actual && test "$(cat err)" = "$expected" || {
        cat actual err
        exit 1
    }
}

# Both CLI builds require the exact selector even when the basename is 72.
cp "$root/tests/003.63" 72.63
cp 72.63 '例 72.63'
for mode in run 072 0x72 72x; do
    status=0
    "$vm" "$mode" 72.63 >actual 2>err || status=$?
    if [ "$status" -ne 1 ] || [ -s actual ] || ! grep -Eq '^[0-9]{8,}$' err || [ "$(wc -l <err)" -ne 1 ]; then
        echo "Expected a numeric diagnostic for $mode" >&2
        exit 1
    fi
done
test "$("$vm" 72 72.63)" = 42
test "$(PATH=/nonexistent TMPDIR=/nonexistent "$vm" 72 '例 72.63')" = 42
test ! -e 63.out && test ! -e 72.s && test ! -e '例 72.s' || exit 1

check '' '' ''
check '01020026510266200210200000200020200' '' 'A\000B\n'
check '100200040200101200020200102200030200' '265 -42 297298' 'A-42\nab\n'
check '100200040200102200030200' '265 297298' 'Aab\n'
check '102200102200800200020200' '265 266' '0\n'
check '101200101200603200020200' '-18446744073709551616 2' '-9223372036854775808\n'
check '70020099014200' '' ''
check '500200990120070220099028200 010200265200' '' 'A'
check '70020099023200900200 x
010200265200' '' 'A'
"$vm" 72 "$root/tests/001.63" </dev/null >actual
printf 'Hello, World!\n' >expected
cmp expected actual
test "$("$vm" 72 "$root/tests/002.63" </dev/null)" = 2
test "$(printf '265 265\n' | "$vm" 72 "$root/tests/004.63")" = 1
test "$("$vm" 72 "$root/tests/006.63" </dev/null)" = 42
test "$(printf '39 3\n' | "$vm" 72 "$root/tests/007.63")" = 42
test "$(printf '0 10000\n' | "$vm" 72 "$root/tests/005.63")" = 10000
test "$("$vm" 72 "$root/tests/003.63")" = 42
# Grow the stack beyond the former 256-word limit.
awk 'BEGIN { for (i=0;i<512;i++) printf "5002009901200"; print "020200" }' > deep.63
test "$("$vm" 72 deep.63)" = 1
error 10010000
error 10020000 a.63 b.63
error 10050000 deep.63 -o out
error 10050000 -s deep.63
error 10050000 a.s
error 10630000 a.txt
error 20010000 missing.63
printf '010200265200000200020' > bad.63
error 320002022 bad.63
printf '000\000' > bad.63
error 30010004 bad.63
printf '7002009901200' > bad.63
error 47007001 bad.63
printf '101200020200' > bad.63
error 61011011 bad.63 </dev/null
printf '100200' > bad.63
for token in 0 3266 265266 22 2x9; do printf '%s' "$token" | error 61011001 bad.63; done
printf '102200' > bad.63
printf '2652x' | error 61011021 bad.63
printf '50020099012005002009900200603200' > bad.63
error 660360327 bad.63
printf '5002009901200524200' > bad.63
error 520152414 bad.63
test ! -e out && test ! -e 63.out && test ! -e 'example 1.s' || exit 1
echo "All direct execution tests passed!"

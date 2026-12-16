#!/bin/sh
set -eu
vm=$1
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

check_file() {
    # Run separately so set -e observes the VM's exit status.
    PATH=/nonexistent TMPDIR=/nonexistent "$vm" 72 "$1" >actual
    printf '%b' "$2" >expected
    cmp expected actual
}

check() {
    printf '%s' "$1" > 'example 1.63'
    printf '%s\n' "$2" >input
    check_file 'example 1.63' "$3" <input
}

error() {
    printf '%s\n' "$1" >expected
    shift
    status=0
    "$vm" 72 "$@" >actual 2>err || status=$?
    test "$status" = 1 && test ! -s actual && cmp -s expected err || {
        cat actual err
        exit 1
    }
}

numeric_diagnostic() {
    # The code depends on the CLI build. Require exactly one LF-terminated line.
    IFS= read -r diagnostic <err || return 1
    printf '%s\n' "$diagnostic" >expected
    cmp -s expected err && LC_ALL=C grep -Eq '^[0-9]{8,}$' err
}

# Both CLI builds require the exact selector even when the basename is 72.
cp "$root/tests/003.63" 72.63
cp 72.63 '例 72.63'
for mode in run 072 0x72 72x; do
    status=0
    "$vm" "$mode" 72.63 >actual 2>err || status=$?
    if [ "$status" -ne 1 ] || [ -s actual ] || ! numeric_diagnostic; then
        echo "Expected a numeric diagnostic for $mode" >&2
        exit 1
    fi
done
check_file 72.63 '42\n' </dev/null
check_file '例 72.63' '42\n' </dev/null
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
check_file "$root/tests/001.63" 'Hello, World!\n' </dev/null
check_file "$root/tests/002.63" '2\n' </dev/null
check_file "$root/tests/003.63" '42\n' </dev/null
printf '265 265\n' | check_file "$root/tests/004.63" '1\n'
printf '0 10000\n' | check_file "$root/tests/005.63" '10000\n'
check_file "$root/tests/006.63" '42\n' </dev/null
printf '39 3\n' | check_file "$root/tests/007.63" '42\n'
# Grow the stack beyond the former 256-word limit.
awk 'BEGIN { for (i=0;i<512;i++) printf "5002009901200"; print "020200" }' > deep.63
check_file deep.63 '1\n' </dev/null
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

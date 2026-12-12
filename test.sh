#!/bin/sh
# End-to-end check: multi-partition build (~90 MB), single-partition build, errors.
set -eu
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

awk 'BEGIN { for (i = 0; i < 2000000; i++) printf "key%d\tv%d_aaaaaaaaaaaaaaaaaaaaaaaaa\n", i, i }' > "$T/a.txt"
awk 'BEGIN { for (i = 0; i < 2500000; i += 7) printf "key%d\tB%d\n", i, i; print "key14\tlast" }' > "$T/b.txt"
printf 'apple\t99\nbanana\t180\nno tab here\norange\t45\napple\t100' > "$T/c.txt"   # dup, bad line, no final \n

fails=0
check() {
    got=$(./queryHash -o "$1" "$2")
    if [ "$3" = NA ]; then want=0; else want=$(printf '1\n%s' "$3"); fi   # spec: "0" / "1\nValue"
    [ "$got" = "$want" ] || { echo "FAIL $2: got '$got' want '$want'"; fails=$((fails + 1)); }
}

./createHash -o "$T/idx" "$T/a.txt" "$T/b.txt" "$T/c.txt"
check "$T/idx" apple 100
check "$T/idx" banana 180
check "$T/idx" key14 last
check "$T/idx" key7 B7
check "$T/idx" key8 v8_aaaaaaaaaaaaaaaaaaaaaaaaa
check "$T/idx" key2100000 B2100000
check "$T/idx" missing NA
check "$T/idx" "" NA
check "$T/idx" Apple NA

# ~250 random keys against an awk reference (last occurrence wins)
awk -F'\t' 'index($0, "\t") { m[$1] = substr($0, length($1) + 2) } END { for (k in m) if (++n % 9973 == 1) print k "\t" m[k] }' \
    "$T/a.txt" "$T/b.txt" "$T/c.txt" > "$T/sample"
while IFS="$(printf '\t')" read -r k v; do check "$T/idx" "$k" "$v"; done < "$T/sample"

# single-partition path, rebuild over an existing index, unrelated file kept
mkdir "$T/small" && touch "$T/small/keep.me"
./createHash -o "$T/small" "$T/a.txt" >/dev/null 2>&1
./createHash -o "$T/small" "$T/c.txt" 2>/dev/null
check "$T/small" orange 45
check "$T/small" key1 NA
[ -f "$T/small/keep.me" ] || { echo "FAIL unrelated file deleted"; fails=$((fails + 1)); }

# errors: nonzero exit, nothing on stdout
for cmd in "./createHash -o $T/e $T/nope.txt" "./queryHash -o $T/nope k" "./queryHash" "./createHash"; do
    if out=$($cmd 2>/dev/null) || [ -n "$out" ]; then echo "FAIL expected error: $cmd"; fails=$((fails + 1)); fi
done

[ "$fails" -eq 0 ] && echo "all tests passed" || { echo "$fails failure(s)"; exit 1; }

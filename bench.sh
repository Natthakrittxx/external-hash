#!/bin/sh
# Build an index from gendata.py output, then check every probe.
#   sh bench.sh [datadir] [idxdir]      (defaults: data, data/idx)
# Reports build time, peak RSS of both programs, query latency, and failures.
set -eu
D=${1:-data}
I=${2:-$D/idx}
[ -f "$D/probes.tsv" ] || { echo "no $D/probes.tsv: run gendata.py first" >&2; exit 2; }
make -s

# peak RSS in MB from `time` output: macOS -l prints bytes, Linux -v prints KB
if [ "$(uname)" = Darwin ]; then TFLAG=-l; else TFLAG=-v; fi
rss() { awk '/maximum resident set size/ { print int($1 / 1048576) } /Maximum resident set size/ { print int($NF / 1024) }' "$1"; }

mkdir -p "$I"
echo "data: $(du -sh "$D"/*.txt | awk '{ s = s " " $1 } END { print s }') ($(ls "$D"/*.txt | wc -l | tr -d ' ') files)"
t0=$(date +%s)
/usr/bin/time $TFLAG ./createHash -o "$I" "$D"/*.txt 2> "$I/build.time"
echo "createHash: $(( $(date +%s) - t0 )) s, peak RSS $(rss "$I/build.time") MB"

fails=0 n=0 maxrss=0
TAB=$(printf '\t')
q0=$(date +%s)
while IFS="$TAB" read -r kind key want; do
    got=$(/usr/bin/time $TFLAG ./queryHash -i "$I" "$key" 2> "$I/q.time")
    r=$(rss "$I/q.time"); [ "$r" -gt "$maxrss" ] && maxrss=$r
    n=$((n + 1))
    [ "$got" = "$want" ] || { fails=$((fails + 1)); [ $fails -le 10 ] && printf 'FAIL [%s] %.60s\n  got  %.60s\n  want %.60s\n' "$kind" "$key" "$got" "$want"; }
done < "$D/probes.tsv"
echo "queryHash: $n probes in $(( $(date +%s) - q0 )) s, peak RSS $maxrss MB"
rm -f "$I/q.time"
[ "$fails" -eq 0 ] && echo "all $n probes passed" || { echo "$fails / $n probes FAILED"; exit 1; }

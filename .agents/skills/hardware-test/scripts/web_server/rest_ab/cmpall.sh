#!/bin/bash
# cmpall.sh A B: compare run 1 and run 2 of two builds (REST rows and the sorted SSE extract); exits 1 only when a
# capture is missing or invalid, differences are printed for reading
cd "$(dirname "$0")" || exit 1
set -o pipefail
f() { ./ssenorm.sh "$1" "$2" | grep -v -e 'Temp Sensor' -e preferences -e 'took a long time' -e 'wifi:N' | sort -u; }
for i in 1 2; do
  echo "== $1 vs $2 run $i"
  OUT=$(python3 -I rest_cmp.py "r-$1-$i.jsonl" "r-$2-$i.jsonl" "$1" "$2") || { echo "$OUT"; exit 1; }
  echo "$OUT" | sed -E -n '/no response in both runs|differing/,$p' | grep -E '^- |no response|differing|: A=|  B='
  [ -s "sse-$1-$i.txt" ] && [ -s "sse-$2-$i.txt" ] || { echo "missing SSE capture for run $i"; exit 1; }
  XA=$(f "sse-$1-$i.txt" "$1") && XB=$(f "sse-$2-$i.txt" "$2") && [ -n "$XA" ] && [ -n "$XB" ] ||
    { echo "SSE extract failed or empty for run $i"; exit 1; }
  if [ "$XA" = "$XB" ]; then
    echo "SSE same ($(echo "$XA" | wc -l) lines)"
  else
    echo SSE-DIFF
    D=$(diff <(echo "$XA") <(echo "$XB")); echo "$D" | head -10
    [ "$(echo "$D" | wc -l)" -gt 10 ] && echo "... $(($(echo "$D" | wc -l) - 10)) more diff lines"
  fi
done
exit 0

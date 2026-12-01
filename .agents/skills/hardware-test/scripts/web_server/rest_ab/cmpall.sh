#!/bin/bash
# cmpall.sh A B: compare run 1 and run 2 of two builds (REST rows and the sorted SSE extract)
cd "$(dirname "$0")" || exit 1
f() { ./ssenorm.sh "$1" "$2" | grep -v -e 'Temp Sensor' -e preferences -e 'took a long time' -e 'wifi:N' | sort -u; }
for i in 1 2; do
  echo "== $1 vs $2 run $i"
  OUT=$(python3 -I rest_cmp.py "r-$1-$i.jsonl" "r-$2-$i.jsonl" "$1" "$2") || { echo "$OUT"; exit 1; }
  echo "$OUT" | sed -n '/differing/,$p' | grep -E '^- |differing|code:|body:|  B='
  [ -s "sse-$1-$i.txt" ] && [ -s "sse-$2-$i.txt" ] || { echo "missing SSE capture for run $i"; exit 1; }
  if diff <(f "sse-$1-$i.txt" "$1") <(f "sse-$2-$i.txt" "$2") > /dev/null; then
    echo "SSE same ($(f "sse-$1-$i.txt" "$1" | wc -l) lines)"
  else
    echo SSE-DIFF
    diff <(f "sse-$1-$i.txt" "$1") <(f "sse-$2-$i.txt" "$2") | head -10
  fi
done

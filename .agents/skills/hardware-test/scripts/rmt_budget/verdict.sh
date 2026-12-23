#!/bin/bash
# verdict.sh CASE...: what TREE's validation says about each case without a board: config errors, RMT memory
# warnings, and which of the case's components were registered in the generated main.cpp.
# env: TREE (esphome checkout), PY (checkout python)
R=$(cd "$(dirname "$0")" && pwd); T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
[ $# -gt 0 ] || { echo "usage: verdict.sh CASE..."; exit 1; }
for c in "$@"; do
  b=$(awk -v c="$c" '$1 == c {print $2}' "$R/cases.txt"); [ -n "$b" ] || { echo "$c: not in cases.txt"; exit 1; }
  G=$R/gen/$c; mkdir -p "$G"
  python3 "$R/gen_case.py" "$c" > "$G/rmt$b.yaml" || exit 1
done
one() {
  c=$1; G=$R/gen/$c; y=$(ls "$G"/rmt*.yaml); b=$(basename "$y" .yaml)
  m=$G/.esphome/build/$b/src/main.cpp
  rm -f "$m"  # never read a main.cpp left by an earlier run
  (cd "$T" && $PY -m esphome compile --only-generate "$y" > "$G/gen.log" 2>&1); rc=$?
  w=$(grep -E "WARNING RMT memory" "$G/gen.log" | sed -E "s/.*these components, (.*) will not fit.*/\1 will not fit/" | head -1)
  e=$(grep -E "each need one|Must be (an even|at most)" "$G/gen.log" | sed -E 's/^ *//' | cut -c1-70 | head -1)
  # Registered ids are the <component>__<id>__pstorage entries of APP_COMPONENT_LIST, or the arguments of
  # App.register_component_() in a checkout from before that table (a baseline to compare with).
  # A failed validation (rc != 0) is an expected outcome and generates nothing
  reg=
  if [ $rc -eq 0 ]; then
    ids=$(perl -ne 'if (/APP_COMPONENT_LIST PROGMEM/) { print "$1\n" while /__(\w+?)__pstorage\b/g }
      elsif (/App\.register_component_\((\w+)/) { print "$1\n" }' "$m")
    # logger is always registered, so no id at all means the format changed
    if [ -n "$ids" ]; then
      reg=$(printf '%s\n' "$ids" | grep -E "^(so|tx|rx)" | tr '\n' ' ')
    else
      reg="ERROR: no registered components found in $m"
    fi
  fi
  echo "$c rc=$rc warn=[${w:-none}] err=[${e:-none}] reg=[$reg]" > "$G/verdict.txt"
}
export -f one; export R T PY
printf '%s\n' "$@" | xargs -P 6 -I{} bash -c 'one "$1"' _ {}
for c in "$@"; do cat "$R/gen/$c/verdict.txt"; done

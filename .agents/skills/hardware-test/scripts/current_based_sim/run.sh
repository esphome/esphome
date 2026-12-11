#!/bin/bash
# run.sh NAME YAML PORT STEP...: build YAML as NAME from TREE, erase the flash, upload over USB, then run drv.py with the steps
# (see drv.py) and print the learning lines from api-NAME.txt. `-s open_duration 50s` style overrides go in EXTRA.
# env: TREE, PY, PIO_CORE, EXTRA
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
N=${1:?name}; Y=${2:?yaml}; P=${3:?port}; shift 3
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
cd "$D" || exit 1
# shellcheck disable=SC2086
TREE=$T PY=$PY "$S/pio_build.sh" compile "$N" "$D/$Y" $EXTRA || exit 1
timeout 120 $PY -m esptool --port "$P" erase-flash > "$N-erase.log" 2>&1 || { echo "erase failed"; exit 1; }
# shellcheck disable=SC2086
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$D/$Y" "$P" $EXTRA || exit 1
H=$("$S/resolve.sh" "$N" 60) || exit 1
echo "## $N $H"
rm -f "api-$N.txt"
$PY drv.py "$H" "api-$N.txt" "$@" > "drv-$N.out" 2>&1; RC=$?
grep -v "STEP num" "drv-$N.out"
grep -a -E "Learned|Not learning|reached. Took|hook" "api-$N.txt"
exit $RC

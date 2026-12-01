#!/bin/bash
# run.sh NAME YAML PORT SECS SCRIPT [ARGS...]: upload YAML as NAME on PORT (unless NOFLASH=1), capture SECS of serial
# log to TAG-log.txt (TAG defaults to NAME), wait for the monitor's first SUM line, then run SCRIPT IP TAG ARGS from
# this directory (output in TAG-scen.log). Summarise with analyze.py / analyze2.py / analyze3.py TAG.
# env: TREE, PY, PIO_CORE, TAG, NOFLASH
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
N=${1:?name}; Y=${2:?yaml}; P=${3:?port}; SECS=${4:?seconds}; SC=${5:?script}; shift 5
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; TAG=${TAG:-$N}
cd "$D" || exit 1
[ "$NOFLASH" = 1 ] || TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$Y" "$P" || exit 1
$PY "$S/serial_capture.py" "$P" "$SECS" "$D/$TAG-log.txt" --ms > "$D/$TAG-capture.err" 2>&1 &
CAP=$!
IP=$("$S/resolve.sh" "$N" 40) || { kill $CAP; exit 1; }
timeout 90 bash -c "until grep -a -q 'SUM t=' '$D/$TAG-log.txt'; do sleep 1; done" ||
  { echo "no SUM line"; kill $CAP; exit 1; }
timeout "$SECS" "./$SC" "$IP" "$TAG" "$@" > "$D/$TAG-scen.log" 2>&1; RC=$?
kill $CAP 2> /dev/null; wait $CAP 2> /dev/null
[ $RC = 0 ] || { echo "$SC failed ($RC), see $TAG-scen.log"; exit 1; }
echo "done $TAG $SC $*"

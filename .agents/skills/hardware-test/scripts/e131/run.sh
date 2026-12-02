#!/bin/bash
# run.sh NAME YAML PORT SECS SCRIPT [ARGS...]: upload YAML as NAME on PORT (unless NOFLASH=1), capture SECS of serial
# log to TAG-log.txt (TAG defaults to NAME; old TAG logs are removed), wait for the monitor's first SUM line, then
# run SCRIPT IP TAG ARGS from this directory (output in TAG-scen.log). Summarise with analyze.py / analyze2.py /
# analyze3.py TAG.
# env: TREE, PY, PIO_CORE, TAG, NOFLASH
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
N=${1:?name}; Y=${2:?yaml}; P=${3:?port}; SECS=${4:?seconds}; SC=${5:?script}; shift 5
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; TAG=${TAG:-$N}
case $Y in /*) ;; *) Y=$PWD/$Y ;; esac  # resolve before the cd
cd "$D" || exit 1
[ "$NOFLASH" = 1 ] || TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$Y" "$P" || exit 1
rm -f "$D/$TAG-ip.txt" "$D/$TAG-send.txt" "$D/$TAG-web.txt" "$D/$TAG-log.txt" "$D/$TAG-scen.log"
# The capture starts before the address and SUM waits, so give it their 130 s on top of SECS
$PY "$S/serial_capture.py" "$P" $((SECS + 130)) "$D/$TAG-log.txt" --ms > "$D/$TAG-capture.err" 2>&1 &
CAP=$!
# The outer timeout runs in its own process group, so an interrupt of run.sh must stop it (and the sender) here
trap 'kill $SCP $CAP 2>/dev/null' EXIT
trap 'exit 130' INT TERM
# Each wait runs in the background with wait, so an interrupt is handled at once
"$S/resolve.sh" "$N" 40 > "$D/$TAG-ip.txt" &
SCP=$!
wait $SCP || exit 1
IP=$(cat "$D/$TAG-ip.txt")
timeout 90 bash -c "until grep -a -q 'SUM t=' '$D/$TAG-log.txt'; do sleep 1; done" &
SCP=$!
wait $SCP || { echo "no SUM line"; exit 1; }
timeout "$SECS" "./$SC" "$IP" "$TAG" "$@" > "$D/$TAG-scen.log" 2>&1 &
SCP=$!
wait $SCP; RC=$?
kill -0 $CAP 2> /dev/null || { echo "capture ended before $SC"; RC=1; }
kill $CAP 2> /dev/null; wait $CAP 2> /dev/null
[ $RC = 0 ] || { echo "$SC failed ($RC), see $TAG-scen.log"; exit 1; }
echo "done $TAG $SC $*"

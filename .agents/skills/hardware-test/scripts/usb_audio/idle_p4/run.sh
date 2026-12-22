#!/bin/bash
# run.sh NAME PHASE[*N]...: compile NAME.yaml from TREE, upload it to the P4 on PORT, capture its 2 Mbaud console log,
# run drive.py. env: TREE (checkout), PORT (console port), DEVICE (device address), BASE (URL serving the FLAC set),
# SECS (capture length, default 140), PY (default $TREE/venv/bin/python), NOFLASH=1 skips the upload.
set -o pipefail
D=$(cd "$(dirname "$0")" && pwd); N=${1:?name}; shift
S=$D/../..; T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
P=${PORT:?set PORT}; DEV=${DEVICE:?set DEVICE}; B=${BASE:?set BASE}; SECS=${SECS:-140}
if [ -z "$NOFLASH" ]; then
  TREE=$T PY=$PY "$S/pio_build.sh" compile "$N" "$D/$N.yaml" || exit 1
  TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$D/$N.yaml" "$P" | tail -1 || exit 1
fi
CAP=$D/cap-$N${CAPSUF:-}.txt
: > "$CAP"  # the readiness and PHASE end checks must not match a previous run
"$PY" "$S/serial_capture.py" "$P" "$SECS" "$CAP" --baud 2000000 --reset > /dev/null 2>&1 &
CP=$!
trap 'kill $CP 2>/dev/null' EXIT
for _ in $(seq 60); do grep -aqE "Speaker interface [0-9]+ connected" "$CAP" 2>/dev/null && break; sleep 1; done
grep -aqE "Speaker interface [0-9]+ connected" "$CAP" || { echo "no 'Speaker interface N connected' line: the USB speaker did not open"; exit 1; }
sleep 4
"$PY" "$D/drive.py" "$DEV" "$B" "$@" > "$D/drv-$N${CAPSUF:-}.txt" 2>&1
RC=$?; echo "drive rc=$RC"
sleep 2
[ $RC = 0 ] || exit $RC
grep -aq "PHASE end" "$CAP" || { echo "no PHASE end in $CAP (capture too short? raise SECS)"; exit 1; }

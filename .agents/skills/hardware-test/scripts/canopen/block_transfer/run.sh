#!/bin/bash
# run.sh SRV CLI PORT_A PORT_B SECS OUT: build and upload gen.py config SRV to board A and CLI to board B (`-` keeps the
# image), capture both from a reset at 460800 for SECS (OUT-a.txt server, OUT-b.txt client) and pair the results with
# ana.py. Both are built first and the server is uploaded last: a Pico server (psrv*) is captured from the boot after
# its upload (USB CDC has no reset line), so it is never `-`. Exits 1 when a build, an upload, either capture or the
# analysis fails.
# env: TREE (checkout under test), PY (python with pyserial, default $TREE/venv/bin/python).
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$(dirname "$D")")
PY=${PY:-${TREE:?set TREE}/venv/bin/python}; export PY
SRV=$1; CLI=$2; A=$3; B=$4; SECS=$5; OUT=$6
RA=--reset
case $SRV in psrv*)
  RA=""
  SN=$($PY "$S/ports.py" --serial-of "$A") || { echo "no USB serial number for $A"; exit 1; } ;;
esac
for n in "$SRV" "$CLI"; do
  [ "$n" = - ] || "$S/pio_build.sh" compile "$n" "$D/$n.yaml" || exit 1
done
for x in "$CLI:$B" "$SRV:$A"; do
  n=${x%%:*}; p=${x#*:}
  [ "$n" = - ] || "$S/pio_build.sh" upload "$n" "$D/$n.yaml" "$p" || exit 1
done
if [ -n "${SN:-}" ]; then
  A=$($PY "$S/ports.py" --wait 2e8a --serial "$SN" --timeout 30) || { echo "$SN did not come back"; exit 1; }
fi
# --ms on both: ana.py drops server lines stamped before the client's CLIREADY
$PY "$S/serial_capture.py" "$A" "$SECS" "$OUT-a.txt" --baud 460800 --ms $RA &
CA=$!
$PY "$S/serial_capture.py" "$B" "$SECS" "$OUT-b.txt" --baud 460800 --ms --reset; EB=$?
wait $CA; EA=$?
[ $EA = 0 ] && [ $EB = 0 ] || { echo "capture failed: server $EA client $EB"; exit 1; }
$PY "$D/ana.py" "$OUT-b.txt" "$OUT-a.txt"

#!/bin/bash
# run.sh SRV CLI PORT_A PORT_B SECS OUT: upload gen.py config SRV to board A and CLI to board B (`-` keeps the image),
# capture both from a reset at 460800 for SECS (OUT-a.txt server, OUT-b.txt client) and pair the results with ana.py.
# env: TREE (checkout under test), PY (python with pyserial, default python3).
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$(dirname "$D")"); PY=${PY:-python3}
SRV=$1; CLI=$2; A=$3; B=$4; SECS=$5; OUT=$6
for x in "$SRV:$A" "$CLI:$B"; do
  n=${x%%:*}; p=${x#*:}
  [ "$n" = - ] || "$S/pio_build.sh" upload "$n" "$D/$n.yaml" "$p" || exit 1
done
$PY "$S/serial_capture.py" "$A" "$SECS" "$OUT-a.txt" --baud 460800 --reset &
CA=$!
$PY "$S/serial_capture.py" "$B" "$SECS" "$OUT-b.txt" --baud 460800 --reset || echo "no client log"
wait $CA || echo "no server log"
$PY "$D/ana.py" "$OUT-b.txt" "$OUT-a.txt"

#!/bin/bash
# run.sh PICO A B PORT_PICO PORT_A PORT_B SECS OUT: build and upload config PICO to the Pico, A to node A and B to node
# B (`-` keeps the image; A `hold` keeps node A in reset, off the bus), then capture all three with drive.py for SECS
# into OUT-a.txt, OUT-b.txt and OUT-p.txt. Pairs: ordp + orda + ordb (send order, A starts it), o10p + hold + o10b
# (10 kbit/s), cop + hold + coc (SDO), mtp + hold + mtc (TX buffers; B is held on the Pico's PHASE hold-b line).
# The Pico is uploaded last and captured from the boot after its upload. Exits 1 when a build, an upload or the
# capture fails, or when an ordp or mtp run stops before its last line.
# env: TREE (checkout under test), PY (python with pyserial, default $TREE/venv/bin/python).
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
PY=${PY:-${TREE:?set TREE}/venv/bin/python}; export PY
P=$1; A=$2; B=$3; PP=$4; PA=$5; PB=$6; SECS=$7; OUT=$8
[ -n "$OUT" ] || { echo "usage: run.sh PICO A B PORT_PICO PORT_A PORT_B SECS OUT"; exit 1; }
for n in "$A" "$B" "$P"; do
  case $n in -|hold) ;; *) "$S/pio_build.sh" compile "$n" "$D/$n.yaml" || exit 1 ;; esac
done
for x in "$A:$PA" "$B:$PB"; do
  n=${x%%:*}; p=${x#*:}
  case $n in -|hold) ;; *) "$S/pio_build.sh" upload "$n" "$D/$n.yaml" "$p" || exit 1 ;; esac
done
DA=(--a "$PA")
[ "$A" = hold ] && DA=(--hold "$PA")
EXTRA=()
case $P in mtp) EXTRA=(--no-reset --expect "PHASE done") ;; ordp) EXTRA=(--expect "ALL DONE") ;; esac
if [ "$P" != - ]; then
  SN=$($PY "$S/ports.py" --serial-of "$PP") || { echo "no USB serial number for $PP"; exit 1; }
  "$S/pio_build.sh" upload "$P" "$D/$P.yaml" "$PP" || exit 1
  PP=$($PY "$S/ports.py" --wait 2e8a --serial "$SN" --timeout 30) || { echo "$SN did not come back"; exit 1; }
fi
$PY "$D/drive.py" "$OUT" "$SECS" "${DA[@]}" --b "$PB" --pico "$PP" "${EXTRA[@]}"

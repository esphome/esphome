#!/bin/bash
# genrun.sh KIT NAME PORT BAUD [SECS]: write KIT's configs into KIT/out with KIT/gen.py (KIT = denon or keeloq), flash
# out/NAME.yaml over serial with pio_build.sh, capture SECS (default 470) from a reset and run KIT/ana.py on it.
# env: TREE (esphome checkout to build from), PY (default $TREE/venv/bin/python)
R=$(cd "$(dirname "$0")" && pwd); K=$R/${1:?denon|keeloq}; N=${2:?name}; P=${3:?port}; B=${4:?baud}; S=${5:-470}
T=${TREE:?set TREE}; export PY=${PY:-$T/venv/bin/python}
O=$K/out; mkdir -p "$O"; $PY "$K/gen.py" "$O" || exit 1
pkill -f "[s]erial_capture.py $P"; sleep 1
"$R/../pio_build.sh" upload "$N" "$O/$N.yaml" "$P" || exit 1
rm -f "$O/$N-serial.txt"
$PY "$R/../serial_capture.py" "$P" "$S" "$O/$N-serial.txt" --baud "$B" --reset > /dev/null 2>&1
grep -a -c DONE "$O/$N-serial.txt"
$PY "$K/ana.py" "$O/$N-serial.txt" | tee "$O/$N-ana.txt"

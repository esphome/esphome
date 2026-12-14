#!/bin/bash
# genrun.sh KIT NAME PORT BAUD [SECS]: write KIT's configs into KIT/out with KIT/gen.py (KIT = denon or keeloq), build
# and flash out/NAME.yaml over serial with pio_build.sh, capture SECS (default 540; the KeeLoq run takes about 490 s)
# from a reset and run KIT/ana.py on it. Exits 1 when the capture or ana.py fails or there is not exactly one DONE.
# env: TREE (esphome checkout to build from), PY (default $TREE/venv/bin/python)
R=$(cd "$(dirname "$0")" && pwd); K=$R/${1:?denon|keeloq}; N=${2:?name}; P=${3:?port}; B=${4:?baud}; S=${5:-540}
set -o pipefail
# denon/ana.py checks a p build for its transmit_denon cases; the build is the last letter of NAME
A=(); [ "${K##*/}" = denon ] && case $N in *p) A=(--build p) ;; *d) A=(--build d) ;; esac
T=${TREE:?set TREE}; export PY=${PY:-$T/venv/bin/python}
O=$K/out; mkdir -p "$O"; $PY "$K/gen.py" "$O" || exit 1
"$R/../pio_build.sh" compile "$N" "$O/$N.yaml" || exit 1
pkill -f "[s]erial_capture.py $P "; sleep 1
"$R/../pio_build.sh" upload "$N" "$O/$N.yaml" "$P" || exit 1
rm -f "$O/$N-serial.txt"
$PY "$R/../serial_capture.py" "$P" "$S" "$O/$N-serial.txt" --baud "$B" --reset > /dev/null ||
  { echo "capture failed (nothing received on $P)"; exit 1; }
D=$(grep -a -c -E '\[mark(:[0-9]+)?\]: DONE([^A-Za-z0-9_]|$)' "$O/$N-serial.txt")
$PY "$K/ana.py" "$O/$N-serial.txt" "${A[@]}" | tee "$O/$N-ana.txt" || { echo "ana.py failed"; exit 1; }
[ "$D" = 1 ] || { echo "INCOMPLETE: $D DONE lines (want 1); raise SECS or look for a reboot"; exit 1; }

#!/bin/bash
# runf.sh NAME PORT: upload NAME.yaml (lgfunc.yaml as a package) from TREE, capture the serial log from a reset into
# NAME-cap.txt (CAPS seconds, default 150) and drive the functional buttons with drive.py.
# env: TREE, PY, PIO_CORE, CAPS
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
N=${1:?name}; P=${2:?port}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
cd "$D" || exit 1
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$D/$N.yaml" "$P" || exit 1
rm -f "$N-cap.txt"
$PY "$S/serial_capture.py" "$P" "${CAPS:-150}" "$N-cap.txt" --reset > /dev/null 2>&1 &
CAP=$!
for _ in $(seq 60); do grep -a -q BOOTDONE "$N-cap.txt" 2>/dev/null && break; sleep 1; done
grep -a -q BOOTDONE "$N-cap.txt" 2>/dev/null || { echo "no BOOTDONE on serial"; kill $CAP; exit 1; }
IP=$("$S/resolve.sh" "$N") || { echo "no address"; kill $CAP; exit 1; }
sleep 3
$PY drive.py "$IP" "$N" > "$N-drive.out" 2>&1; RC=$?
sleep 3
kill $CAP 2>/dev/null; wait $CAP 2>/dev/null
[ $RC = 0 ] || { echo "drive failed"; exit 1; }
echo "done $N"

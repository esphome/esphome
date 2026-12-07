#!/bin/bash
# runb.sh NAME PORT BOOTS: compile and upload NAME.yaml (lcbench.yaml as a package) from TREE, then capture BOOTS
# boots, each after a reset through the serial adapter, to NAME-b<N>.txt (old NAME-b*.txt removed first); summarise
# with `ana.py NAME...`.
# env: TREE (checkout under test), PY (default $TREE/venv/bin/python), PIO_CORE
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
N=${1:?name}; P=${2:?port}; B=${3:?boots}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
cd "$D" || exit 1
TREE=$T PY=$PY "$S/pio_build.sh" compile "$N" "$D/$N.yaml" || exit 1
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$D/$N.yaml" "$P" || exit 1
RC=0
rm -f "$N"-b*.txt
for b in $(seq 1 "$B"); do
  $PY "$S/serial_capture.py" "$P" 25 "$N-b$b.txt" --reset > /dev/null 2>&1 || { echo "$N boot $b: capture failed"; RC=1; }
  grep -a -q RESEND "$N-b$b.txt" || { echo "$N boot $b: no RESEND"; RC=1; }
done
echo "done $N"
exit $RC

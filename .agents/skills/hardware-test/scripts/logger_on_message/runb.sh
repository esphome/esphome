#!/bin/bash
# runb.sh NAME PORT BOOTS: upload NAME.yaml (lgbench.yaml as a package) from TREE, then reset the board BOOTS times
# through the serial adapter and run one bench.py round per boot; summarise with `ana.py NAME...`.
# Only boots after an adapter reset compare: the first boot after a serial flash runs faster on the ESP8266.
# env: TREE, PY, PIO_CORE
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
N=${1:?name}; P=${2:?port}; B=${3:?boots}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
cd "$D" || exit 1
RC=0
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$D/$N.yaml" "$P" || exit 1
for b in $(seq 1 "$B"); do
  rm -f "$N-rst.txt"
  $PY "$S/serial_capture.py" "$P" 3 "$N-rst.txt" --reset > /dev/null 2>&1
  # the reset pulse only happens on a successful first open; no serial output is fine (UART logging off)
  if [ ! -f "$N-rst.txt" ] || head -1 "$N-rst.txt" | grep -q "open failed"; then echo "no reset before boot $b"; exit 1; fi
  sleep 10
  IP=$("$S/resolve.sh" "$N" 40) || { echo "no address"; exit 1; }
  sleep 5
  $PY bench.py "$IP" "$N-b$b" 1 > "$N-b$b-bench.out" 2>&1 || { echo "bench failed"; tail -3 "$N-b$b-bench.out"; RC=1; }
done
echo "done $N"
exit $RC

#!/bin/bash
# run.sh NAME PORT: mbsim.py as the modbus server on PORT (the board's USB serial bridge, UART0) plus a bounded API log
# capture of NAME.yaml (`esphome: name: NAME` + `packages: c: !include common.yaml`, already flashed) for SECS (default
# 200). Writes NAME-mb.jsonl and NAME-api.txt; check them with `mbcheck.py NAME` and `crc16ref.py NAME-api.txt`.
# env: TREE (checkout the device was built from), PY (default $TREE/venv/bin/python), SECS
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
N=${1:?name}; P=${2:?port}; SECS=${SECS:-200}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
cd "$D" || exit 1
IP=$("$S/resolve.sh" "$N" 40) || { echo "no address for $N"; exit 1; }
$PY mbsim.py "$P" $((SECS + 5)) "$N-mb.jsonl" &
SIM=$!
(cd "$T" && PYTHONPATH=$T PYTHONUNBUFFERED=1 timeout "$SECS" "$PY" -m esphome logs "$D/$N.yaml" --device "$IP") \
  > "$N-api.txt" 2>&1
rc=$?
# 124 is the timeout ending a full capture; anything else means the capture stopped early
[ $rc -eq 124 ] || { kill $SIM; echo "API capture exited early (rc=$rc), see $N-api.txt"; exit 1; }
wait $SIM || { echo "mbsim failed"; exit 1; }
echo "done $N: $(grep -c CRCV "$N-api.txt") CRCV, $(wc -l < "$N-mb.jsonl") sim lines"

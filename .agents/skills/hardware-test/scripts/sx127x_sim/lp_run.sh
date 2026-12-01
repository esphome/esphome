#!/bin/bash
# lp_run.sh NAME PORT SECS [BAUD]: flash NAME's factory image (built from NAME.yaml in this folder) with esptool, then
# capture from a reset for SECS into run-NAME.txt; summarise with `lp_an.py run-NAME.txt`. env: PY (default python3)
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
N=${1:?name}; P=${2:?port}; SECS=${3:?seconds}; U=${4:-460800}
PY=${PY:-python3}
FP=$D/.esphome/build/$N/.pioenvs/$N/firmware.factory.bin; FI=$D/.esphome/build/$N/build/firmware.factory.bin
[ -f "$FP" ] && [ -f "$FI" ] && { echo "both $FP and $FI exist; delete the stale one"; exit 1; }
F=$FP; [ -f "$F" ] || F=$FI
$PY -m esptool --port "$P" --baud "$U" write-flash 0x0 "$F" > "$D/$N-flash.log" 2>&1 ||
  { echo flash failed; tail -3 "$D/$N-flash.log"; exit 1; }
grep -a "Hash of data verified" "$D/$N-flash.log" | tail -1
$PY "$S/serial_capture.py" "$P" "$SECS" "$D/run-$N.txt" --reset || exit 1
grep -a -c "LP RESULT" "$D/run-$N.txt"; grep -a -m1 "LP ALLDONE" "$D/run-$N.txt" || { echo "no LP ALLDONE"; exit 1; }

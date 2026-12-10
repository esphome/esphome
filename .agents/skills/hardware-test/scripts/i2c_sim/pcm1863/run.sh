#!/bin/bash
# run.sh NAME: flash the factory image of a built NAME.yaml, capture serial while pcmdrive.py runs every scenario.
# env: W (directory holding NAME.yaml, its .esphome build and pcmdrive.py output), PORT, PY
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$(dirname "$D")")
W=${W:?set W to the directory holding the built yaml}; PORT=${PORT:?set PORT}; PY=${PY:-python3}
cd "$W" || exit 1
N=${1:?name}; F=$PWD/.esphome/build/$N/build/firmware.factory.bin
$PY -m esptool --chip esp32 -p "$PORT" -b 460800 write-flash 0x0 "$F" > "$N-upload.log" 2>&1 ||
  { echo upload failed; tail -3 "$N-upload.log"; exit 1; }
$PY "$S/serial_capture.py" "$PORT" 300 "serial-$N.txt" --reset --baud 460800 > "$N-capture.err" 2>&1 &
CAP=$!
sleep 8
IP=$("$S/resolve.sh" "$N" 40) || { kill $CAP; exit 1; }
rm -f "drive-$N.txt"
PYTHONPATH=$S timeout 280 $PY "$D/pcmdrive.py" "$IP" "drive-$N.txt" > "drive-$N.log" 2>&1; RC=$?; echo "drive exit $RC"
sleep 2; kill $CAP 2>/dev/null; wait $CAP 2>/dev/null
[ $RC = 0 ] || { tail -5 "drive-$N.log"; exit $RC; }
grep -aq PCMF "serial-$N.txt" 2>/dev/null || { echo "no PCMF lines in serial-$N.txt"; tail -3 "$N-capture.err"; exit 1; }
echo "$N crash=$(grep -a -c -E 'Guru|abort\(\)|Backtrace' "serial-$N.txt") lines=$(wc -l < "drive-$N.txt")"

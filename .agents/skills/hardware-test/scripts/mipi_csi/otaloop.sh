#!/bin/bash
# otaloop.sh NAME YAML SERIAL_LOG [N]: N (default 5) OTA uploads of YAML as NAME while camdrv.py keeps a stream open;
# counts the resets that SERIAL_LOG (a running serial_capture.py of the board) shows during each OTA.
# env: TREE, PY, PIO_CORE
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
N=${1:?name}; Y=${2:?yaml}; LOG=${3:?serial log}; CNT=${4:-5}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; FAIL=0; L0=$(wc -c < "$LOG")
for k in $(seq $((CNT + 1))); do  # the extra pass checks the API and camera after the last OTA
  IP=$(grep -a "IP Address" "$LOG" | tail -1 | awk '{print $NF}')
  [ -n "$IP" ] || { echo "no IP address in $LOG"; exit 1; }
  UP=0
  for _ in $(seq 90); do
    $PY -c "import socket; socket.create_connection(('$IP', 6053), 2)" 2> /dev/null && { UP=1; break; }
    sleep 2
  done
  [ $UP = 1 ] || { echo "OTA $k: API at $IP did not come back"; exit 1; }
  sleep 5
  timeout 200 $PY "$D/camdrv.py" "$IP" stream 150 "$D/ota-$N-$k" > "$D/ota-$N-$k-cam.txt" 2>&1 &
  CP=$!
  for _ in $(seq 30); do grep -a -q "FIRST frame" "$D/ota-$N-$k-cam.txt" && break; sleep 1; done
  grep -a -q "FIRST frame" "$D/ota-$N-$k-cam.txt" ||
    { echo "OTA $k: no camera frame before the upload"; kill $CP; exit 1; }
  # past the 60 s safe mode write; camdrv fails a stream that stalls
  [ "$k" -gt "$CNT" ] && { wait $CP || { echo "camera stream after the last OTA failed"; FAIL=1; }; break; }
  R0=$(grep -a -c "rst:" "$LOG"); S0=$(wc -c < "$LOG")
  TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$Y" "$IP" > "$D/ota-$N-$k.log" 2>&1
  rc=$?; [ $rc = 0 ] || FAIL=1
  sleep 30
  R1=$(grep -a -c "rst:" "$LOG")
  # the board logs after every OTA; a log that did not grow means the capture died and resets=0 is not a result
  [ "$(wc -c < "$LOG")" -gt "$S0" ] || { echo "OTA $k: $LOG did not grow, is the serial capture running?"; FAIL=1; }
  kill $CP 2> /dev/null; wait $CP 2> /dev/null
  echo "OTA $k rc=$rc result=$(tail -1 "$D/ota-$N-$k.log" | cut -c1-120) resets=$((R1 - R0))" \
    "frames=$(grep -a -o 'STAT frames=[0-9]*' "$D/ota-$N-$k-cam.txt" | tail -1)"
  [ $((R1 - R0)) -gt 0 ] && grep -a "rst:" "$LOG" | tail -$((R1 - R0)) | sed 's/^/   /'
done
# the OTA reboot itself is a SW_CPU_RESET; a crash or watchdog reset anywhere in the run fails it
tail -c +$((L0 + 1)) "$LOG" | grep -a -q -E "Guru|WDT|abort\(\)|assert failed|stack overflow|Brownout" && FAIL=1
exit $FAIL

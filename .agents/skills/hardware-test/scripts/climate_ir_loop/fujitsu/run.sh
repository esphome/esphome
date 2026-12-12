#!/bin/bash
# run.sh RUN PORT pr|base [FILTER]: capture the serial log (460800) from a reset, run drive.py without API logs (raw
# dumps over the API delay the state updates by seconds) and leave RUN.jsonl and RUN-ser.txt in the current directory.
# env: PY, CAP_S (capture seconds, default 700)
K=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$(dirname "$K")"); N=${1:?run}; P=${2:?port}; WHICH=${3:?pr|base}
PY=${PY:-python3}
pkill -f "[s]erial_capture.py $P "; sleep 1
rm -f "$N-ser.txt"
$PY "$S/serial_capture.py" "$P" "${CAP_S:-700}" "$N-ser.txt" --baud 460800 --reset > /dev/null 2>&1 &
CP=$!
trap 'kill $CP 2>/dev/null' EXIT
IP=
for _ in $(seq 1 60); do
  IP=$(LC_ALL=C grep -a -o -E "IP Address: [0-9.]+" "$N-ser.txt" 2>/dev/null | tail -1 | cut -d' ' -f3)
  [ -n "$IP" ] && break; sleep 2
done
[ -z "$IP" ] && { echo "no IP in $N-ser.txt"; exit 1; }
sleep 3
NOLOG=1 $PY "$K/drive.py" "$IP" "$N.jsonl" "$WHICH" ${4:+"$4"} || { echo "drive.py failed"; exit 1; }
sleep 3
echo "$N steps=$(grep -c '"type": "step"' "$N.jsonl") raw=$(LC_ALL=C grep -a -c 'Received Raw' "$N-ser.txt")" \
  "boots=$(LC_ALL=C grep -a -c 'Running through setup\|rst cause' "$N-ser.txt")"

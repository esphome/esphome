#!/bin/bash
# run.sh NAME FLOW... : serial upload of NAME (heap1.yaml for oih*, main.yaml otherwise), capture serial for the whole
# run into out-NAME/, run oidrive.py for each FLOW in order, then count boots and panics.
# env: TREE (checkout under test), PORT (serial port), HOST_IP (this machine, serves the images on 8765),
#      PY (default $TREE/venv/bin/python), CAPS (capture seconds, 1500), MIN (soak minutes, 10)
# Needs secrets.yaml (wifi_ssid, wifi_password, api_key) next to base.yaml and www/ from `mkimg.py www`.
K=$(cd "$(dirname "$0")" && pwd); N=${1:?name}; shift
T=${TREE:?set TREE}; P=${PORT:?set PORT}; H=${HOST_IP:?set HOST_IP}; PY=${PY:-$T/venv/bin/python}
S=$K/../..; O=$K/out-$N; mkdir -p "$O"
API_KEY=$(sed -n 's/^api_key: *//p' "$K/secrets.yaml" | tr -d '"'); export API_KEY
Y=main.yaml; case $N in oih*) Y=heap1.yaml;; esac
TREE=$T PY=$PY bash "$S/pio_build.sh" upload "$N" "$K/$Y" "$P" -s url_base "http://$H:8765" || exit 1
pkill -f "[s]erial_capture.py $P"
$PY "$S/serial_capture.py" "$P" "${CAPS:-1500}" "$O/serial.txt" --reset > /dev/null 2>&1 &
CAP=$!; trap 'kill $CAP 2>/dev/null' EXIT
IP=""
for _ in $(seq 40); do
  IP=$(grep -a -o -E "IP Address: [0-9.]+" "$O/serial.txt" 2>/dev/null | tail -1 | awk '{print $3}'); [ -n "$IP" ] && break; sleep 1
done
[ -n "$IP" ] || { echo "device not found"; exit 1; }
for F in "$@"; do
  (cd "$O" && timeout 1200 $PY "$K/oidrive.py" "$IP" "$H" "$N" "$F" "${MIN:-10}" > "$N-$F.out" 2>&1); echo "$F rc=$?"
done
kill $CAP 2>/dev/null; sleep 1
echo "serial: boots $(grep -a -c 'OIBOOT\|rst:0x' "$O/serial.txt") panics $(grep -a -c -E 'Guru|abort\(\)|Backtrace|Task wdt' "$O/serial.txt")"

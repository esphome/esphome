#!/bin/bash
# run.sh NAME FLOW... : serial upload of NAME (heap1.yaml for oih*, main.yaml otherwise), capture serial for the whole
# run into out-NAME/, run oidrive.py for each FLOW in order, then count resets, boots and panics. Exits 1 if a
# flow failed (oidrive.py exits 1 on a failed case, a FAIL line, a soak mismatch or error, or a validator leak), on a
# panic, or when the serial log does not show exactly the one reset and boot from --reset.
# env: TREE (checkout under test), PORT (serial port), HOST_IP (this machine, serves the images on 8765),
#      PY (default $TREE/venv/bin/python), MIN (soak minutes, 10), CAPS (capture seconds, default enough for every
#      flow to run to its timeout: at least 1200 s, or MIN*60+600 s, per flow), GAP_LIMIT_MS (100; 0 for a dev
#      baseline, which blocks by design) and HEAP_TOL (2048) go to oidrive.py
# Needs secrets.yaml (wifi_ssid, wifi_password, api_key) next to base.yaml and www/ from `mkimg.py www`.
K=$(cd "$(dirname "$0")" && pwd); N=${1:?name}; shift
T=${TREE:?set TREE}; P=${PORT:?set PORT}; H=${HOST_IP:?set HOST_IP}; PY=${PY:-$T/venv/bin/python}
S=$K/../..; O=$K/out-$N; mkdir -p "$O"
API_KEY=$($PY -c 'import sys, yaml; print(yaml.safe_load(open(sys.argv[1]))["api_key"])' "$K/secrets.yaml") || exit 1
export API_KEY
TO=$(( ${MIN:-10} * 60 + 600 )); [ $TO -lt 1200 ] && TO=1200
Y=main.yaml; case $N in oih*) Y=heap1.yaml;; esac
pkill -f "[s]erial_capture.py $P"; sleep 1
for A in compile upload; do
  D=""; [ $A = upload ] && D=$P
  TREE=$T PY=$PY bash "$S/pio_build.sh" $A "$N" "$K/$Y" $D -s url_base "http://$H:8765" || exit 1
done
: > "$O/serial.txt"  # a reused NAME must not hand the IP search the last run's address
$PY "$S/serial_capture.py" "$P" "${CAPS:-$(( $# * TO + 120 ))}" "$O/serial.txt" --reset > /dev/null 2>&1 &
CAP=$!; trap 'kill $CAP 2>/dev/null' EXIT
IP=""
for _ in $(seq 40); do
  IP=$(grep -a -o -E "IP Address: [0-9.]+" "$O/serial.txt" 2>/dev/null | tail -1 | awk '{print $3}'); [ -n "$IP" ] && break; sleep 1
done
[ -n "$IP" ] || { echo "device not found"; exit 1; }
RC=0
for F in "$@"; do
  (cd "$O" && timeout $TO $PY "$K/oidrive.py" "$IP" "$H" "$N" "$F" "${MIN:-10}" > "$N-$F.out" 2>&1)
  R=$?; echo "$F rc=$R"; [ $R = 0 ] || RC=1
done
kill -0 $CAP 2>/dev/null || { echo "serial capture ended before the flows did; raise CAPS"; RC=1; }
kill $CAP 2>/dev/null; sleep 1
PAN=$(grep -a -c -E 'Guru|abort\(\)|Backtrace|Task wdt' "$O/serial.txt")
BOOTS=$(grep -a -c OIBOOT "$O/serial.txt"); RST=$(grep -a -c 'rst:0x' "$O/serial.txt")
echo "serial: resets $RST boots $BOOTS panics $PAN"
# serial_capture.py --reset pulses EN once: exactly one rst:0x and one boot. A missed boot, a panic or a later
# reset or boot fails the run.
[ "$PAN" = 0 ] && [ "$BOOTS" = 1 ] && [ "$RST" = 1 ] || { echo "FAIL: expected 1 reset and 1 boot, no panic"; RC=1; }
exit $RC

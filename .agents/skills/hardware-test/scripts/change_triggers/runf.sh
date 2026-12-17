#!/bin/bash
# runf.sh NAME PORT [SOAK_S]: compile and upload NAME.yaml from TREE, capture the serial log, then the prime run and
# restart, the main run and restart, and a seeded random soak (default 900 s). Compare builds with norm.sh, soaks with
# soakana.py.
# Set RESET=1 for boards whose USB bridge resets the chip (ESP8266) so the capture starts from a reset.
# env: TREE, PY, PIO_CORE
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
N=${1:?name}; P=${2:?port}; SOAK=${3:-900}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
cd "$D" || exit 1
rm -f "$N-cap.txt" "$N-soak.json"
TREE=$T PY=$PY "$S/pio_build.sh" compile "$N" "$D/$N.yaml" || exit 1
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$D/$N.yaml" "$P" || exit 1
R=(); [ "${RESET:-0}" = 1 ] && R=(--reset)
$PY "$S/serial_capture.py" "$P" $((SOAK + 600)) "$N-cap.txt" "${R[@]}" > "$N-cap.err" 2>&1 &
CAP=$!
fail() { echo "$1"; kill $CAP 2>/dev/null; wait $CAP 2>/dev/null; exit 1; }
boots() { n=$(grep -a -c BOOTDONE "$N-cap.txt" 2>/dev/null); echo "${n:-0}"; }
waitboot() {
  for _ in $(seq 90); do
    [ "$(boots)" -ge "$1" ] && return 0
    kill -0 $CAP 2>/dev/null || { echo "serial capture exited"; return 1; }
    sleep 1
  done
  echo "no boot $1"; return 1
}
waitboot 1 || fail "no first boot"
B1=$(boots)
IP=$("$S/resolve.sh" "$N") || fail "no address"
sleep 3
$PY drive.py "$IP" "$N-prime" prime > "$N-prime.out" 2>&1 || fail "prime failed"
waitboot 2 || fail "no restart after prime"; sleep 6
$PY drive.py "$IP" "$N-main" main > "$N-main.out" 2>&1 || fail "main failed"
waitboot 3 || fail "no restart after main"; sleep 8; B3=$(boots)
[ "$B3" = $((B1 + 2)) ] || fail "extra reboot before the soak ($B1 then $B3 boots)"
$PY drive.py "$IP" "$N-soak" soak "$SOAK" > "$N-soak.out" 2>&1 || fail "soak failed"
sleep 3
kill -0 $CAP 2>/dev/null || fail "serial capture exited before the soak ended"
[ "$(boots)" = "$B3" ] || fail "the board rebooted during the soak"
kill $CAP 2>/dev/null; wait $CAP 2>/dev/null
echo "done $N"

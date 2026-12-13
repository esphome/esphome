#!/bin/bash
# run.sh LABEL TREE DEVICE_HOST:PORT IMAGE SERIAL_LOG [proxy fault options...]
# One OTA upload through proxy.py with espota2 from TREE. Writes LABEL-client.log, LABEL-proxy.log and
# LABEL-dev.log (the lines a running serial capture added to SERIAL_LOG, waiting up to 40 s for the reboot after a
# success) in the cwd, then prints a summary; exits 1 unless every fault option given fired (its TOTALS counter is
# above 0), the proxy logged no FATAL or Traceback, the upload succeeded and the device booted the new image (a boot
# line within 40 s, no nonzero "Unsuccessful boot attempts"). A fault option set to 0 is off and needs no counter. env: MAX_REACHED (client override), LPORT (default 18266), PY (python).
LABEL=$1 TREE=$2 TARGET=$3 IMG=$4 SER=$5; shift 5
D=$(cd "$(dirname "$0")" && pwd); PY=${PY:-python3}; LPORT=${LPORT:-18266}
[ -r "$SER" ] || { echo "== $LABEL serial log $SER missing or unreadable"; exit 1; }
L0=$(wc -l < "$SER")
$PY -u "$D/proxy.py" --port "$LPORT" --target "$TARGET" "$@" > "$LABEL-proxy.log" 2>&1 &
PP=$!; sleep 0.5
if ! kill -0 $PP 2>/dev/null || ! grep -q listening "$LABEL-proxy.log"; then
  echo "== $LABEL proxy did not start"; tail -5 "$LABEL-proxy.log"; kill $PP 2>/dev/null; exit 1
fi
PYTHONPATH=$TREE timeout 1500 $PY -u "$D/client.py" "$LPORT" "$IMG" > "$LABEL-client.log" 2>&1
CRC=$?
kill -TERM $PP; wait $PP 2>/dev/null
BOOTED=
if grep -q "RESULT rc=0" "$LABEL-client.log"; then
  BOOTED=0
  for _ in $(seq 40); do
    tail -n +"$((L0 + 1))" "$SER" | grep -aqE "Running through setup|Log initialized|Unsuccessful boot" && {
      BOOTED=1
      break
    }
    sleep 1
  done
  sleep 2
fi
tail -n +"$((L0 + 1))" "$SER" > "$LABEL-dev.log"
echo "== $LABEL"
grep -aE "espota2 from|overridden|Connecting to|Link is lossy|UDP failed on the last|Using UDP|staying on TCP|using TCP|handshake reply|Retrying in|WARNING|ERROR|Update took|OTA successful|RESULT" "$LABEL-client.log" | cut -c1-200
grep -aE "HOLD|CLOSE|RESET|COUNTERS|FINAL|TOTALS|unreachable|stopped|err |failed|FATAL|Traceback" "$LABEL-proxy.log"
grep -aE "esphome.ota|\]\[ota:|Update complete|Running through setup|Log initialized|Unsuccessful boot" "$LABEL-dev.log" | cut -c1-160
# A fault option must show its counter in TOTALS, or the run tested nothing.
NEED=; set -- "$@" ""
while [ $# -gt 1 ]; do
  case $1 in
    --hold-first-reply=*) awk "BEGIN{exit !(${1#*=} > 0)}" && NEED="$NEED held" ;;
    --hold-first-reply) awk "BEGIN{exit !($2 > 0)}" && NEED="$NEED held" ;;
    --drop-large=*) awk "BEGIN{exit !(${1#*=} > 0)}" && NEED="$NEED udp_dropped" ;;
    --drop-large) awk "BEGIN{exit !($2 > 0)}" && NEED="$NEED udp_dropped" ;;
    # Connections are numbered from 1, so a list without a positive number closes nothing.
    --close-conn=*) echo "${1#*=}" | tr , '\n' | awk '$1 > 0 {f = 1} END {exit !f}' && NEED="$NEED closed_early" ;;
    --close-conn) echo "$2" | tr , '\n' | awk '$1 > 0 {f = 1} END {exit !f}' && NEED="$NEED closed_early" ;;
    --reset-at=*) awk "BEGIN{exit !(${1#*=} > 0)}" && NEED="$NEED resets" ;;
    --reset-at) awk "BEGIN{exit !($2 > 0)}" && NEED="$NEED resets" ;;
  esac
  shift
done
TOT=$(grep -a TOTALS "$LABEL-proxy.log" | tail -1); BAD=0
for F in $NEED; do
  if ! echo "$TOT" | grep -qE " $F=[1-9]"; then
    echo "== $LABEL FAIL: fault not triggered ($F=0 or no TOTALS)"; BAD=1
  fi
done
grep -aqE "FATAL|Traceback" "$LABEL-proxy.log" && { echo "== $LABEL FAIL: proxy error"; BAD=1; }
if ! grep -aq "RESULT rc=0" "$LABEL-client.log"; then
  echo "== $LABEL FAILED client exit $CRC$([ $CRC = 124 ] && echo ' (TIMEOUT)')"
  grep -a -A3 Traceback "$LABEL-client.log" | tail -4; BAD=1
fi
if [ "$BOOTED" = 0 ]; then
  echo "== $LABEL FAIL: no boot line in the serial log within 40 s of the upload"; BAD=1
elif grep -aqE "Unsuccessful boot attempts: [1-9]" "$LABEL-dev.log"; then
  echo "== $LABEL FAIL: safe mode counted unsuccessful boots after the upload"; BAD=1
fi
exit $BAD

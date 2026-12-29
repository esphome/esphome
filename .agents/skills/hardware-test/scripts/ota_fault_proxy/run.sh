#!/bin/bash
# run.sh LABEL TREE DEVICE_HOST:PORT IMAGE SERIAL_LOG [proxy fault options...]
# One OTA upload through proxy.py with espota2 from TREE. Writes LABEL-client.log, LABEL-proxy.log and
# LABEL-dev.log (the lines a running serial capture added to SERIAL_LOG, waiting up to 40 s for the reboot after a
# success) in the cwd, then prints a summary; exits 1 unless every fault option given fired (its TOTALS counter is
# above 0), the proxy logged no FATAL, Traceback or relay loss (udp_send_err or udp_d2c_err above 0, datagram lost,
# upstream connect failed, reply reader stopped), the upload succeeded and the device booted the new image (a boot
# line within 40 s after the device's last "Update complete", and no nonzero "Unsuccessful boot attempts" after it).
# A fault option set to 0 is off and needs no counter; --close-conn needs closed_early to reach the count of distinct
# positive connection numbers. env: MAX_REACHED (client override), LPORT (default 18266), PY (python).
LABEL=$1 TREE=$2 TARGET=$3 IMG=$4 SER=$5; shift 5
D=$(cd "$(dirname "$0")" && pwd); PY=${PY:-python3}; LPORT=${LPORT:-18266}
[ -r "$SER" ] || { echo "== $LABEL serial log $SER missing or unreadable"; exit 1; }
L0=$(wc -l < "$SER")
# Serial lines after the device's last "Update complete"; fails when it logged none, so an earlier boot cannot pass.
after_update() {
  tail -n +"$((L0 + 1))" "$SER" | awk '/Update complete/ {n = NR} {l[NR] = $0} END {
    if (!n) exit 1
    for (i = n + 1; i <= NR; i++) print l[i]
  }'
}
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
    after_update | grep -aqE "Running through setup|Log initialized|Unsuccessful boot" && {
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
    --close-conn=* | --close-conn)
      [ "$1" = --close-conn ] && V=$2 || V=${1#*=}
      N=$(echo "$V" | tr , '\n' | awk '$1 > 0 && !s[$1 + 0]++ {n++} END {print n + 0}')
      [ "$N" -gt 0 ] && NEED="$NEED closed_early:$N" ;;
    --reset-at=*) awk "BEGIN{exit !(${1#*=} > 0)}" && NEED="$NEED resets" ;;
    --reset-at) awk "BEGIN{exit !($2 > 0)}" && NEED="$NEED resets" ;;
  esac
  shift
done
TOT=$(grep -a TOTALS "$LABEL-proxy.log" | tail -1); BAD=0
[ -n "$TOT" ] || { echo "== $LABEL FAIL: no TOTALS line"; BAD=1; }
for F in $NEED; do
  K=${F%%:*} N=1; [ "$K" != "$F" ] && N=${F#*:}
  V=$(echo "$TOT" | sed -nE "s/.* $K=([0-9]+).*/\1/p")
  if [ "${V:-0}" -lt "$N" ]; then
    echo "== $LABEL FAIL: fault not triggered ($K=${V:-0}, need $N, or no TOTALS)"; BAD=1
  fi
done
grep -aqE "FATAL|Traceback" "$LABEL-proxy.log" && { echo "== $LABEL FAIL: proxy error"; BAD=1; }
# Datagrams or connections the relay lost on its own; no fault option causes these.
for K in udp_send_err udp_d2c_err; do
  V=$(echo "$TOT" | sed -nE "s/.* $K=([0-9]+).*/\1/p")
  if [ -z "$V" ]; then
    [ -n "$TOT" ] && { echo "== $LABEL FAIL: no $K in the TOTALS line"; BAD=1; }
  elif [ "$V" -gt 0 ]; then
    echo "== $LABEL FAIL: relay lost data ($K=$V)"; BAD=1
  fi
done
grep -aqE "datagram lost|upstream connect failed|reply reader stopped" "$LABEL-proxy.log" &&
  { echo "== $LABEL FAIL: relay error (datagram lost, upstream connect failed or reply reader stopped)"; BAD=1; }
if ! grep -aq "RESULT rc=0" "$LABEL-client.log"; then
  echo "== $LABEL FAILED client exit $CRC$([ $CRC = 124 ] && echo ' (TIMEOUT)')"
  grep -a -A3 Traceback "$LABEL-client.log" | tail -4; BAD=1
fi
if [ "$BOOTED" = 0 ] && ! after_update > /dev/null; then
  echo "== $LABEL FAIL: the device logged no Update complete"; BAD=1
elif [ "$BOOTED" = 0 ]; then
  echo "== $LABEL FAIL: no boot line within 40 s after the device's Update complete"; BAD=1
elif [ "$BOOTED" = 1 ] && after_update | grep -aqE "Unsuccessful boot attempts: [1-9]"; then
  echo "== $LABEL FAIL: safe mode counted unsuccessful boots after the upload"; BAD=1
fi
exit $BAD

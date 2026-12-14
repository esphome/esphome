#!/bin/bash
# cycles.sh LABEL N PLAY_S GAP_S: N Sendspin streams of PLAY_S seconds with GAP_S of silence between them (each stream
# end is a finish that must reach STOPPED before the next start); API log, acoustic monitor, endtimes.py. Env: lib.sh,
# RATE (stream rate, default 48000).
. "$(dirname "$0")/lib.sh"; L=$1; N=$2; P=$3; G=$4
T=$(( N * (P + G + 6) + 10 ))
rm -f "$L"-*.txt "$L"-*.log "$L".wav*
apilog "$T" "$L-dev.txt" &
sleep 2
mic $((T - 4)) "$L.wav" &
MP=$!
FAILED=0
for i in $(seq "$N"); do
  echo "$(now) cycle $i start" >> "$L-cycles.log"
  serve --play "$P" ${PCM:+--pcm "$PCM"} --rate "${RATE:-48000}" < /dev/null >> "$L-ss.log" 2>&1 || {
    echo "cycle $i: serve exited $?" >&2; FAILED=$((FAILED + 1)); }
  echo "$(now) cycle $i end" >> "$L-cycles.log"
  sleep "$G"
done
wait $MP; MRC=$?
wait
tones "$L.wav" --min-gap-ms 1000; TRC=$?
$PY "$(dirname "$0")/endtimes.py" "$L-dev.txt" "$N"; ERC=$?
RC=0
[ "$FAILED" -eq 0 ] || { echo "FAIL: serve failed in $FAILED of $N cycles" >&2; RC=1; }
# MIC unset: both are 0
[ "$MRC" -eq 0 ] && [ "$TRC" -eq 0 ] || { echo "FAIL: mic recording exited $MRC, tonetrace exited $TRC" >&2; RC=1; }
[ "$ERC" -eq 0 ] || { echo "FAIL: endtimes.py exited $ERC" >&2; RC=1; }
exit $RC

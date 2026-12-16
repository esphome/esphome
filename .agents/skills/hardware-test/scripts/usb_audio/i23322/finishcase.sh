#!/bin/bash
# finishcase.sh LABEL: N presses of BTN (default "Gate start-finish", N default 10) during a stream, then a second 30 s
# stream: the mixer must reach Stopped after the first and the second must play. Env: lib.sh, BTN, N.
. "$(dirname "$0")/lib.sh"; L=$1; N=${N:-10}
rm -f "$L"-*.txt "$L"-*.log "$L"-2nd.wav*
apilog $((N * 8 + 90)) "$L-dev.txt" &
sleep 2
serve --play $((N * 8 + 15)) ${PCM:+--pcm "$PCM"} < /dev/null > "$L-ss.log" 2>&1 &
SS=$!
sleep 10
for _ in $(seq "$N"); do press "${BTN:-Gate start-finish}"; sleep $((5 + RANDOM % 3)); done
wait $SS; RC1=$?
sleep 8
# unstamped marker: the checks below split the capture into the first and the second stream
echo "FINISHCASE SECOND STREAM" >> "$L-dev.txt"
mic 25 "$L-2nd.wav" &
serve --play 30 ${PCM:+--pcm "$PCM"} < /dev/null > "$L-ss2.log" 2>&1; RC2=$?
wait
TONE=$(tones "$L-2nd.wav" --min-gap-ms 2000); TRC=$?; printf '%s\n' "$TONE" | head -3
grep -a -E "Stream ended|Stream Started|speaker_mixer:.*(Stopped|Starting)|speaker_source_media_player:.*State|over its|finish completed" \
  "$L-dev.txt" | cut -c1-110
FAIL=0
! grep -a -q "held finish: helper task not created" "$L-dev.txt" ||
  { echo "FAIL: a Held finish helper task was not created" >&2; FAIL=1; }
[ "$RC1" -eq 0 ] || { echo "FAIL: first serve exited $RC1" >&2; FAIL=1; }
[ "$RC2" -eq 0 ] || { echo "FAIL: second serve exited $RC2" >&2; FAIL=1; }
# the last mixer state before the second stream must be Stopped
LAST=$(sed '/^FINISHCASE SECOND STREAM$/q' "$L-dev.txt" | grep -a -E "speaker_mixer:.*(Stopped|Starting)" | tail -1)
case $LAST in *Stopped*) ;; *) echo "FAIL: no speaker_mixer: Stopped after the first stream" >&2; FAIL=1 ;; esac
sed '1,/^FINISHCASE SECOND STREAM$/d' "$L-dev.txt" | grep -a -q "Stream Started" ||
  { echo "FAIL: no Stream Started for the second stream" >&2; FAIL=1; }
if [ -n "$MIC" ]; then
  # tonetrace prints "windows=N tone=K (P%) ..." first; a failed run or tone=0 means the second stream was not heard
  grep -q "^windows=[0-9]* tone=[1-9]" <<< "$TONE" && [ "$TRC" -eq 0 ] ||
    { echo "FAIL: no tone heard in $L-2nd.wav (tonetrace exit $TRC)" >&2; FAIL=1; }
else
  echo "NOTE: MIC unset, the second stream was not checked by ear (device log only)" >&2
fi
[ "$FAIL" -eq 0 ] && echo "PASS: mixer Stopped after the first stream, second stream started${MIC:+ and heard}"
exit $FAIL

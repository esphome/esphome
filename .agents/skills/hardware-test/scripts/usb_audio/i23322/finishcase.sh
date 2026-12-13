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
wait $SS
sleep 8
mic 25 "$L-2nd.wav" &
serve --play 30 ${PCM:+--pcm "$PCM"} < /dev/null > "$L-ss2.log" 2>&1
wait
tones "$L-2nd.wav" --min-gap-ms 2000 | head -3
grep -a -E "Stream ended|Stream Started|speaker_mixer:.*(Stopped|Starting)|speaker_source_media_player:.*State|over its|finish completed" \
  "$L-dev.txt" | cut -c1-110

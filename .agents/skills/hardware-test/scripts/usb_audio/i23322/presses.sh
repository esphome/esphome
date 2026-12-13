#!/bin/bash
# presses.sh LABEL "Button A" N_A ["Button B" N_B ...]: press the case buttons of cases.yaml in random order, 4 to 7 s
# apart, during one Sendspin stream sized to the press count; API log, acoustic monitor, presssum.py. Env: lib.sh.
. "$(dirname "$0")/lib.sh"; L=$1; shift
SEQ=(); while [ $# -gt 1 ]; do for _ in $(seq "$2"); do SEQ+=("${1// /_}"); done; shift 2; done
SEQ=($(printf '%s\n' "${SEQ[@]}" | sort -R))  # spaces are _ here, so splitting is safe
T=$(( ${#SEQ[@]} * 9 + 25 ))  # 4 to 7 s sleep plus the API press per button
rm -f "$L"-*.txt "$L"-*.log "$L".wav*
apilog $((T + 15)) "$L-dev.txt" &
sleep 2
serve --play "$T" ${PCM:+--pcm "$PCM"} < /dev/null > "$L-ss.log" 2>&1 &
SS=$!
sleep 6
mic $((T - 8)) "$L.wav" &
MP=$!
sleep 4
for b in "${SEQ[@]}"; do
  echo "$(now) ${b//_/ }" >> "$L-presses.log"; press "${b//_/ }"; sleep $((4 + RANDOM % 4))
done
wait $SS; RC=$?
wait $MP; MRC=$?
wait
tones "$L.wav" --min-gap-ms 2000; TRC=$?
$PY "$(dirname "$0")/presssum.py" "$L-dev.txt" || RC=1
[ "$RC" -eq 0 ] || echo "FAIL: serve exited non-zero or a press left playback stalled" >&2
# MIC unset: both are 0
[ "$MRC" -eq 0 ] && [ "$TRC" -eq 0 ] || { echo "FAIL: mic recording exited $MRC, tonetrace exited $TRC" >&2; RC=1; }
exit $RC

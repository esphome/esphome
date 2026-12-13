#!/bin/bash
# run.sh LABEL SECONDS COUNT [volhammer.py options]: a Sendspin stream, the API log, the acoustic monitor and COUNT
# random volume changes over the API. Server-side volume: echo "vol 30" > LABEL.fifo while it runs. Env: lib.sh.
. "$(dirname "$0")/lib.sh"; L=$1; T=$2; N=$3; shift 3
# the hammer stops 12 s before the stream ends; shorter streams give it no time (or no limit)
[ "$T" -ge 20 ] 2>/dev/null || { echo "usage: run.sh LABEL SECONDS COUNT [volhammer.py options], SECONDS >= 20" >&2; exit 2; }
rm -f "$L"-*.txt "$L"-*.log "$L"-*.csv "$L".wav*
apilog $((T + 30)) "$L-dev.txt" &
AL=$!
sleep 2
mkfifo "$L.fifo" 2>/dev/null; (exec 3>"$L.fifo"; sleep $((T + 20))) &
serve --play "$T" ${PCM:+--pcm "$PCM"} --bits "${BITS:-16}" < "$L.fifo" > "$L-ss.log" 2>&1 &
SS=$!
sleep 6
mic $((T - 8)) "$L.wav" &
MP=$!
sleep 2
# stop before the stream ends, so the end of playback is not counted or taken for a stall
$PY "$U/volhammer.py" "$ADDR" "$N" "$L-vol.csv" --for $((T - 12)) "$@" > "$L-hammer.log" 2>&1; rc=$?
wait $SS || { echo "FAIL: serve exited non-zero (see $L-ss.log)" >&2; rc=1; }
wait $AL || { echo "FAIL: API log capture exited non-zero" >&2; rc=1; }
wait $MP || { echo "FAIL: mic recording exited non-zero" >&2; rc=1; }
wait; rm -f "$L.fifo"
# captured first: head closing the pipe early would fail tonetrace
TONE=$(tones "$L.wav" --min-gap-ms 2000 --csv "$L-tone.csv") ||
  { echo "FAIL: tonetrace on $L.wav exited non-zero" >&2; rc=1; }
[ -z "$TONE" ] || printf '%s\n' "$TONE" | head -20
tail -2 "$L-hammer.log"; echo "volume changes: $(grep -a -c ',vol,' "$L-vol.csv")"
grep -a -i -E "over its buffer|ring space|Dropped|transfer errors|Failed|took a long|State changed|\[E\]" "$L-dev.txt" |
  cut -c16-220 | sort | uniq -c | sort -rn | head -20
# an empty capture (or only apilogcap's own CONNECT FAILED markers) would hide the warnings above
[ "$(grep -a '^\[' "$L-dev.txt" 2>/dev/null | grep -v -c ' APILOGCAP ')" -gt 0 ] ||
  { echo "FAIL: $L-dev.txt is missing or has no stamped device lines" >&2; rc=1; }
# rc: the hammer (no PLAYING seen), serve, the API log capture, an empty capture, the mic or tonetrace failed
exit $rc

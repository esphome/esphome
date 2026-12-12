#!/bin/bash
# runvar.sh NAME YAML PORT [STREAM_SECS]: upload one camera variant, capture the boot and run log, request 3 single
# images, then stream for STREAM_SECS (default 30) and print the boot facts, trigger counts and any reset.
# env: TREE, PY, PIO_CORE
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
N=${1:?name}; Y=${2:?yaml}; P=${3:?port}; SECS=${4:-30}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; L=$D/$N-boot.log
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$Y" "$P" || exit 1
: > "$L"  # a reused NAME must not show the previous boot
$PY "$S/serial_capture.py" "$P" $((SECS + 400)) "$L" --reset > "$D/$N-capture.err" 2>&1 &
CAP=$!
for _ in $(seq 60); do grep -a -q "IP Address" "$L" 2> /dev/null && break; sleep 2; done
IP=$(grep -a -m1 "IP Address" "$L" | awk '{print $NF}')
[ -n "$IP" ] || { echo "no IP address in $L"; kill $CAP; exit 1; }
echo "boot: $(grep -a -E 'BUILDTAG|PID=|Sensor format|Capture format|Resolution:|Frame rate:|Flip:|\[E\]|sensor runs at' "$L" |
  sed 's/^\[[0-9:]*\]//' | sort -u | tr '\n' '|')"
sleep 5
timeout 90 $PY "$D/camdrv.py" "$IP" single 3 "$D/img-$N" > "$D/$N-single.txt" 2>&1
RC1=$?
grep SINGLE "$D/$N-single.txt"
timeout $((SECS + 60)) $PY "$D/camdrv.py" "$IP" stream "$SECS" "$D/str-$N" > "$D/$N-stream.txt" 2>&1
RC2=$?
grep -E "RESULT|after stop|stream_stop|\[E\]" "$D/$N-stream.txt" | sort -u | head
echo "stream_start lines: $(grep -a -c stream_start "$L")"
grep -a -E "Guru|abort|panic|Reset Reason|rst:" "$L" | head -5
kill -0 $CAP 2> /dev/null || { echo "serial capture died early: see $D/$N-capture.err"; exit 1; }
kill $CAP 2> /dev/null
grep -a -q -E "Guru|abort\(|panic|WDT|assert failed|stack overflow|Brownout" "$L" && { echo "crash in $L"; exit 1; }
# only the API's stream timeout fires on_stream_stop, so the stream run must leave one
grep -a -q "TRIG stream_stop" "$L" || { echo "no TRIG stream_stop in $L after the stream ended"; exit 1; }
[ $RC1 -eq 0 ] && [ $RC2 -eq 0 ] ||
  { echo "camera driver failed (single rc=$RC1, stream rc=$RC2): see $D/$N-single.txt and $D/$N-stream.txt"; exit 1; }

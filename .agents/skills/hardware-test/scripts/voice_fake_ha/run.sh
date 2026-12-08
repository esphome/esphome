#!/bin/bash
# run.sh NAME CASE[:REPEAT]...: build NAME.yaml from TREE, upload it to the BOX on PORT, capture its serial log and run
# fakeha.py cases against it; exits 2 when the build, upload, resolve or TTS server fails before any case runs, and 1
# when a case's driver fails, the capture ends early, has no device lines, shows a panic or a reboot after the
# first start, or a cut repeat lacks its CUT line and failed write. Writes cap-NAME$CAPSUF.txt and
# drv-NAME$CAPSUF-CASE.txt next to this script.
# env: TREE (checkout), PORT (serial port), API_KEY (the build's api_key_va), PY (default $TREE/venv/bin/python),
#      NOFLASH=1 skips the upload, CAPSUF (capture file suffix), TTS_HOST (address the BOX reaches this computer on),
#      RESTART_DELAY, RUN_END_DELAY, CHAIN_SCRIPT, EXPECT_DROP (passed to fakeha.py)
# The TTS server (ttssrv.py on 8766) is started once and reused by later runs; after changing ttssrv.py or the
# tone, stop it with: pkill -f "ttssrv.py 8766"
D=$(cd "$(dirname "$0")" && pwd); N=${1:?name}; shift; S=$D/..
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; P=${PORT:?set PORT}; : "${API_KEY:?set API_KEY}"
cd "$D" || exit 1
if [ -z "$NOFLASH" ]; then
  TREE=$T PY=$PY "$S/pio_build.sh" compile "$N" "$D/$N.yaml" || exit 2
  TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$D/$N.yaml" "$P" || exit 2
fi
[ -s www/tone.flac ] || { mkdir -p www && ffmpeg -y -loglevel error -f lavfi -i sine=frequency=440:duration=1.5 \
  -af volume=-20dB -ac 1 -ar 16000 -c:a flac www/tone.tmp.flac && mv www/tone.tmp.flac www/tone.flac; } || exit 2
"$PY" "$S/serial_capture.py" "$P" 1500 "cap-$N$CAPSUF.txt" > "cap-$N$CAPSUF.log" 2>&1 &
CAP=$!
trap 'kill $CAP 2>/dev/null' EXIT
IP=$("$S/resolve.sh" "$N" 40) || exit 2
MYIP=${TTS_HOST:-$(python3 -c 'import socket, sys; s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.connect((sys.argv[1], 9)); print(s.getsockname()[0])' "$IP")}
[ -n "$MYIP" ] || { echo "no local address toward $IP; set TTS_HOST"; exit 2; }
pgrep -f "[t]tssrv.py 8766" > /dev/null || { ("$PY" ttssrv.py 8766 www srv.log > srv-err.log 2>&1 &); sleep 1; }
curl -sf -o /dev/null "http://$MYIP:8766/ok/probe-$$.flac" ||
  { echo "TTS server on 8766 does not answer, see srv-err.log"; exit 2; }
# a server left running from another checkout logs elsewhere, and the TTS checks would then read the wrong log
grep -q "/ok/probe-$$.flac" srv.log 2>/dev/null ||
  { echo "TTS server on 8766 does not log to $D/srv.log; stop it with: pkill -f \"ttssrv.py 8766\""; exit 2; }
echo "$N at $IP, tts base http://$MYIP:8766"
sleep 5
export API_KEY RESTART_DELAY=${RESTART_DELAY:-4.0} TTS_LOG=$D/srv.log
RC=0
for c in "$@"; do
  name=${c%%:*}; rep=${c#*:}; [ "$rep" = "$c" ] && rep=1
  echo "--- $N $name x$rep"
  timeout 600 "$PY" fakeha.py "$IP" "http://$MYIP:8766" "$name" "$rep" > "drv-$N$CAPSUF-$name.txt" 2>&1 ||
    { echo "driver failed for $name (exit $?), see $D/drv-$N$CAPSUF-$name.txt"; RC=1; }
  grep -E "DONE|NO START|no restart|chain:|cont:|cut:|gaps|no stop|still up|never served|never requested|EXPECT_DROP|PIPELINE TASK" "drv-$N$CAPSUF-$name.txt"
  sleep 3
done
sleep 2
kill -0 $CAP 2>/dev/null || { echo "capture ended before the last case, see cap-$N$CAPSUF.log"; RC=1; }
grep -aq "vat" "cap-$N$CAPSUF.txt" || { echo "no device lines in cap-$N$CAPSUF.txt, see cap-$N$CAPSUF.log"; RC=1; }
# a panic anywhere, or a reboot after the first start command (the flash reset comes before it), fails the run
awk '/Guru Meditation|abort\(\)|Backtrace/ || (go && /BOOTMARK|rst:/) { print "crash or reboot: " $0; bad = 1 }
  /vat.*CMD / { go = 1 } END { exit bad }' "cap-$N$CAPSUF.txt" || RC=1
# each cut repeat must show the injected send failure: a CUT line, then the failed write
CUTS=0; for c in "$@"; do [ "${c%%:*}" = cut ] && { r=${c#*:}; [ "$r" = "$c" ] && r=1; CUTS=$((CUTS + r)); }; done
GOT=$(awk '/CUT fd=[0-9]+ t=/ { p = 1 } p && /Packet write failed/ { n++; p = 0 } END { print n + 0 }' "cap-$N$CAPSUF.txt")
[ "$GOT" -ge "$CUTS" ] || { echo "cut: $GOT of $CUTS repeats show CUT fd= then Packet write failed"; RC=1; }
exit $RC

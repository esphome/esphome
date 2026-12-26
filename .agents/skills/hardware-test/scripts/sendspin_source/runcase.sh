#!/bin/bash
# runcase.sh LABEL PORT DEVICE CLIENT_ID CODECS SECONDS [CYCLES]: serial capture + sssrc.py + srccheck.py
# env: PY (python with esphome for the capture), SSPY (python with aiosendspin, av, pillow and numpy),
#      PATTERN=1 checks the S3 loopback counter/tone pattern (not for BOX-3 microphone recordings)
D=$(cd "$(dirname "$0")" && pwd); L=$1; P=$2; IP=$3; CID=$4; CODECS=$5; S=$6; CY=${7:-1}
PY=${PY:-python3}; SSPY=${SSPY:-python3}
# each label records into its own directory, so cleaning one never touches another (flac vs flac-2)
rm -rf "${D:?}/rec/${L:?usage: runcase.sh LABEL PORT DEVICE CLIENT_ID CODECS SECONDS [CYCLES]}"; mkdir -p "$D/rec/$L"; rm -f "$D/$L-dev.txt" "$D/$L-srv.txt"
# budget: 60 s to connect, then per cycle the recording plus up to 20 s start wait, 1 s stop and the 3 s gap
B=$((60 + CY * (S + 25)))
timeout $((B + 60)) "$PY" "$D/../serial_capture.py" "$P" $((B + 30)) "$D/$L-dev.txt" > /dev/null 2>&1 &
CP=$!; trap 'kill $CP 2>/dev/null; wait $CP 2>/dev/null' EXIT
sleep 2
RC=0
timeout "$B" "$SSPY" "$D/sssrc.py" "ws://$IP:8928/sendspin" "$D/rec/$L/$L" --codecs "$CODECS" --seconds "$S" \
  --cycles "$CY" --approve "$CID" > "$D/$L-srv.txt" 2>&1 || { echo "sssrc failed:"; tail -20 "$D/$L-srv.txt"; RC=1; }
sleep 3; kill $CP 2>/dev/null; wait $CP 2>/dev/null
grep -E "START|END|FRAMES|WARN|NO |ERROR|Traceback" "$D/$L-srv.txt" | grep -v "removed source@v1_support"
grep -aq "SRC streaming started" "$D/$L-dev.txt" || { echo "serial capture $L-dev.txt has no device log"; RC=1; }
grep -aq "TONEGEN FAILED" "$D/$L-dev.txt" && { echo "tone generator failed during $L; counter breaks are not stream losses"; RC=1; }
for f in "$D/rec/$L/$L"-[0-9]*.wav; do
  [ -e "$f" ] || { echo "no recording"; exit 1; }
  R=$("$SSPY" "$D/srccheck.py" "$f" ${PATTERN:+--pattern} 2>&1) || { RC=1; R="FAILED: $R"; }
  echo "$(basename "$f"): $(echo "$R" | cut -c1-400)"
done
exit $RC

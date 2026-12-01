#!/bin/bash
# runcase.sh LABEL PORT DEVICE CLIENT_ID CODECS SECONDS [CYCLES]: serial capture + sssrc.py + srccheck.py
# env: PY (python with esphome for the capture), SSPY (python with aiosendspin, av, pillow and numpy)
D=$(cd "$(dirname "$0")" && pwd); L=$1; P=$2; IP=$3; CID=$4; CODECS=$5; S=$6; CY=${7:-1}
PY=${PY:-python3}; SSPY=${SSPY:-python3}
mkdir -p "$D/rec"
( timeout $((S * CY + 120)) "$PY" "$D/../serial_capture.py" "$P" $((S * CY + 30 + CY * 8)) "$D/$L-dev.txt" \
  > /dev/null 2>&1 & )
sleep 2
timeout $((S * CY + 100)) "$SSPY" "$D/sssrc.py" "ws://$IP:8928/sendspin" "$D/rec/$L" --codecs "$CODECS" --seconds "$S" \
  --cycles "$CY" --approve "$CID" > "$D/$L-srv.txt" 2>&1
grep -E "START|END|WARN|NO " "$D/$L-srv.txt" | grep -v "removed source@v1_support"
for f in "$D/rec/$L"-*.wav; do echo "$(basename "$f"): $("$SSPY" "$D/srccheck.py" "$f" --pattern | cut -c1-400)"; done

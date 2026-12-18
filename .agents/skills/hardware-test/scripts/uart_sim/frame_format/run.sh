#!/bin/bash
# run.sh NAME esp8266|esp32s3 SECONDS: LengthFrameReader FrameFormat A/B (#23337). Generates frcases.h, expect.txt
# and NAME.yaml with gen.py, builds and flashes it from TREE and captures SECONDS of log to NAME-cap.txt from a
# reset; exits 1 unless the capture reaches ALL CASES DONE. Compare a PR and a dev capture with
# compare.py PR_CAP DEV_CAP expect.txt. Run it from a scratch directory; it copies frsim.hpp there.
# env: TREE, PY, FRM_PORT (the board), BUILD_LOCK (optional, see ../../pio_build.sh)
D=$PWD; H=$(cd "$(dirname "$0")" && pwd); S=$(cd "$H/../.." && pwd)
N=${1:?name}; K=${2:?esp8266|esp32s3}; SECS=${3:?seconds}
P=${FRM_PORT:?set FRM_PORT}; T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
cp "$H/frsim.hpp" "$D/" || exit 1
BAUD=115200; [ "$K" = esp8266 ] && BAUD=460800
$PY "$H/gen.py" "$N" "$K" > "$D/$N.yaml" || exit 1
"$S/pio_build.sh" compile "$N" "$D/$N.yaml" || exit 1
"$S/pio_build.sh" upload "$N" "$D/$N.yaml" "$P" || exit 1
rm -f "$D/$N-cap.txt"
$PY "$S/serial_capture.py" "$P" "$SECS" "$D/$N-cap.txt" --baud "$BAUD" --reset > /dev/null 2>&1 || {
  echo "FAIL: $N capture failed"; exit 1; }
echo "$N capture lines $(wc -l < "$D/$N-cap.txt")"
grep -a -q "ALL CASES DONE" "$D/$N-cap.txt" || { echo "FAIL: $N did not finish the cases"; exit 1; }

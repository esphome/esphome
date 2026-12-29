#!/bin/bash
# run_nd.sh NAME BOARD VARIANT PLAN SECONDS: per-node mode, time remaining and flow level check (#23397, #23399).
# Generates NAME.yaml with gen_nd.py (BOARD 66|32, VARIANT n1|m397|m399|combo), builds and flashes it, captures
# SECONDS of log to NAME-ser.txt from a reset, drives the selects with drive_nd.py (PLAN n1|m397|none) and ends with
# check_nd.py on the capture. Run it from a scratch directory holding copies of ducond.hpp and secrets.yaml.
# env: TREE, PY, DUCO_PORT (the board), BUILD_LOCK (optional, see ../../pio_build.sh)
D=$PWD; H=$(cd "$(dirname "$0")" && pwd); S=$(cd "$H/../.." && pwd)
N=${1:?name}; B=${2:?66|32}; V=${3:?variant}; PLAN=${4:?plan}; SECS=${5:?seconds}
P=${DUCO_PORT:?set DUCO_PORT}; T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
$PY "$H/gen_nd.py" "$N" "$B" "$V" > "$D/$N.yaml" || exit 1
"$S/pio_build.sh" compile "$N" "$D/$N.yaml" || exit 1
"$S/pio_build.sh" upload "$N" "$D/$N.yaml" "$P" || exit 1
$PY "$S/serial_capture.py" "$P" "$SECS" "$D/$N-ser.txt" --reset > /dev/null 2>&1 &
CAP=$!; RC=0
if IP=$("$S/resolve.sh" "$N" 60); then
  sleep 2
  $PY "$H/drive_nd.py" "$IP" "$PLAN" "$D/$N-drive.txt" > "$D/$N-drive.out" 2>&1 || { echo "drive_nd.py failed"; RC=1; }
else
  echo "ERROR: $N.local did not resolve, no selects driven"; RC=1
fi
wait $CAP || { echo "serial capture failed"; RC=1; }
$PY "$H/check_nd.py" "$D/$N-ser.txt" "$D/$N-drive.txt" || RC=1
exit $RC

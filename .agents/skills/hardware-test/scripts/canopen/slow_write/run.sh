#!/bin/bash
# run.sh SRV CLI PORT_A PORT_B SECS OUT [PLAN]: build server.yaml as SRV and client.yaml as CLI (with -s plan PLAN,
# default 0), upload SRV to node A and CLI to node B (`-` keeps the image), capture both from a reset at 460800 for
# SECS into OUT-a.txt (server) and OUT-b.txt (client), then print the client's RES and DONE lines. Name the builds
# after the tree (srv-pr, srv-dev) so a PR and a dev build never share a build directory. Exits 1 when a build, an
# upload or a capture fails, a RES line is FAIL or no DONE line arrived.
# env: TREE (checkout under test), PY (python with pyserial, default $TREE/venv/bin/python).
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$(dirname "$D")")
PY=${PY:-${TREE:?set TREE}/venv/bin/python}; export PY
SRV=$1; CLI=$2; A=$3; B=$4; SECS=$5; OUT=$6; PLAN=${7:-0}
[ -n "$OUT" ] || { echo "usage: run.sh SRV CLI PORT_A PORT_B SECS OUT [PLAN]"; exit 1; }
[ "$SRV" = - ] || { "$S/pio_build.sh" compile "$SRV" "$D/server.yaml" && "$S/pio_build.sh" upload "$SRV" "$D/server.yaml" "$A"; } || exit 1
[ "$CLI" = - ] || { "$S/pio_build.sh" compile "$CLI" "$D/client.yaml" -s plan "$PLAN" &&
  "$S/pio_build.sh" upload "$CLI" "$D/client.yaml" "$B" -s plan "$PLAN"; } || exit 1
# the server starts first so its heartbeat runs before the client's start_delay ends
$PY "$S/serial_capture.py" "$A" "$SECS" "$OUT-a.txt" --baud 460800 --ms --reset &
CA=$!
sleep 1.5
$PY "$S/serial_capture.py" "$B" "$((SECS - 2))" "$OUT-b.txt" --baud 460800 --ms --reset; EB=$?
wait $CA; EA=$?
[ $EA = 0 ] && [ $EB = 0 ] || { echo "capture failed: server $EA client $EB"; exit 1; }
grep -a -E "RES |DONE" "$OUT-b.txt" | cut -c1-400
grep -a -q "DONE pass=" "$OUT-b.txt" || { echo "no DONE line: raise SECS"; exit 1; }
! grep -a -q "RES FAIL" "$OUT-b.txt"

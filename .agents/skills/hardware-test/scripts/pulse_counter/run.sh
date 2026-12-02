#!/bin/bash
# run.sh NAME: build NAME.yaml from TREE, upload it to PORT, then a 300 s capture of one harness run from a reset.
# Writes NAME-cap.txt and NAME-events.txt (BOOT/START/BURST/RATE/GLITCH/DONE lines) next to the yaml.
# env: TREE (checkout), PORT (serial port), PY (default $TREE/venv/bin/python)
D=$(cd "$(dirname "$0")" && pwd); N=${1:?name}; S=$D/..
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; P=${PORT:?set PORT}
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$D/$N.yaml" "$P" || exit 1
"$PY" "$S/serial_capture.py" "$P" 300 "$D/$N-cap.txt" --reset > /dev/null 2>&1
grep -a -E "\[pcd" "$D/$N-cap.txt" > "$D/$N-events.txt"
echo "$N: $(grep -c . "$D/$N-events.txt") events, $(grep -a -c -E "Guru|panic|abort|rst cause|Rebooting" "$D/$N-cap.txt") crash lines"

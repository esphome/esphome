#!/bin/bash
# run.sh NAME [SECONDS]: build NAME.yaml from TREE, upload it to PORT and capture one harness run from a reset
# (default 80 s) to NAME-cap.txt; prints the case count. Compare `grep "RE case="` of a PR and a dev capture.
# env: TREE (checkout), PORT (serial port), PY (default $TREE/venv/bin/python)
D=$(cd "$(dirname "$0")" && pwd); N=${1:?name}; S=$D/..
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; P=${PORT:?set PORT}
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$D/$N.yaml" "$P" || exit 1
sleep 1
"$PY" "$S/serial_capture.py" "$P" "${2:-80}" "$D/$N-cap.txt" --reset > /dev/null 2>&1
grep -a -c "RE case=" "$D/$N-cap.txt"

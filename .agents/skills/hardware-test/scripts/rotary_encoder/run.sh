#!/bin/bash
# run.sh NAME [SECONDS]: build YAML (default NAME.yaml) as NAME from TREE, upload it to PORT and capture one harness
# run from a reset (default 80 s) to NAME-cap.txt; prints the case count. Compare `grep "RE case="` of a PR and a dev
# capture. env: TREE (checkout), PORT (serial port), YAML, PY (default $TREE/venv/bin/python)
D=$(cd "$(dirname "$0")" && pwd); N=${1:?name}; S=$D/..; Y=${YAML:-$D/$N.yaml}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; P=${PORT:?set PORT}
TREE=$T PY=$PY "$S/pio_build.sh" compile "$N" "$Y" || exit 1
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$Y" "$P" || exit 1
sleep 1
"$PY" "$S/serial_capture.py" "$P" "${2:-80}" "$D/$N-cap.txt" --reset > /dev/null 2>&1 || { echo "$N: no capture"; exit 1; }
grep -a -c "RE case=" "$D/$N-cap.txt"

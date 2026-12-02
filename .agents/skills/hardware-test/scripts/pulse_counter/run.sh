#!/bin/bash
# run.sh NAME: build YAML (default NAME.yaml) as NAME from TREE, upload it to PORT, then a 300 s capture of one
# harness run from a reset. Writes NAME-cap.txt and NAME-events.txt (BOOT/START/BURST/RATE/GLITCH/DONE lines) next
# to the yaml. Exits 1 on no capture, a crash line or no DONE line.
# env: TREE (checkout), PORT (serial port), YAML, PY (default $TREE/venv/bin/python)
D=$(cd "$(dirname "$0")" && pwd); N=${1:?name}; S=$D/..; Y=${YAML:-$D/$N.yaml}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; P=${PORT:?set PORT}
TREE=$T PY=$PY "$S/pio_build.sh" compile "$N" "$Y" || exit 1
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$Y" "$P" || exit 1
"$PY" "$S/serial_capture.py" "$P" 300 "$D/$N-cap.txt" --reset > /dev/null 2>&1 || { echo "$N: no capture"; exit 1; }
grep -a -E "\[pcd" "$D/$N-cap.txt" > "$D/$N-events.txt"
C=$(grep -a -c -E "Guru|panic|abort|rst cause|Rebooting|Exception \(|Soft WDT|wdt reset|CRASH DETECTED" "$D/$N-cap.txt")
echo "$N: $(grep -c . "$D/$N-events.txt") events, $C crash lines"
[ "$C" = 0 ] && grep -q "DONE heap=" "$D/$N-events.txt" || { echo "$N: FAIL (crash or no DONE)"; exit 1; }

#!/bin/bash
# run.sh NAME PORT SCENARIO [drive.py options]: build NAME.yaml (from gen.py) from TREE, erase the flash, flash it,
# then run drive.py SCENARIO (presets, diag or boot) with the simulator on PORT. Results in rNAME-sim.log, -api.log and
# -results.txt. The erase matters: saved quiet and airflow settings otherwise carry over between builds.
# env: TREE, PY, PIO_CORE
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D")
N=${1:?name}; P=${2:?port}; SC=${3:?scenario}; shift 3
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
rm -f "$D/r$N"-*
TREE=$T PY=$PY "$S/pio_build.sh" compile "$N" "$D/$N.yaml" || exit 1
$PY -m esptool --port "$P" erase-flash > "$D/$N-erase.log" 2>&1 || { echo "erase failed"; exit 1; }
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$D/$N.yaml" "$P" || exit 1
sleep 12
H=$("$S/resolve.sh" "$N") || { echo "no address for $N"; exit 1; }
echo "host $H"
PYTHONUNBUFFERED=1 timeout 900 $PY "$D/drive.py" "$H" "$P" "$D/r$N" "$SC" --reset "$@"

#!/bin/bash
# run.sh LABEL PORT: generate binary_sensors.yaml, build and flash touch.yaml as touch-LABEL over serial from TREE,
# read its API log for 60 s and write LABEL.ev (event lines, timestamps and source lines stripped) for a diff against
# another run.
# env: TREE (checkout under test), PY
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$(dirname "$D")")
V=${1:?label}; P=${2:?port}; N=touch-$V
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
cd "$D" && $PY gen.py || exit 1
TREE=$T PY=$PY "$S/pio_build.sh" compile "$N" "$D/touch.yaml" || exit 1
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$D/touch.yaml" "$P" || exit 1
A=$("$S/resolve.sh" "$N") || { echo "no address"; exit 1; }
(cd "$T" && PYTHONPATH=$T PYTHONUNBUFFERED=1 PLATFORMIO_CORE_DIR=${PIO_CORE:-$D/pio} timeout 60 \
  $PY -m esphome -s name "$N" logs "$D/touch.yaml" --device "$A" > "$D/$N-api.txt" 2>&1)
grep -a -E "\[ev|sim|\[W\]|rdm6300" "$D/$N-api.txt" | sed -E 's/^\[[0-9:.]+\]//; s/\[([^]:]+):[0-9]+\]/[\1]/g' > "$D/$V.ev"
echo "$V: ev=$(grep -c '\[ev' "$D/$V.ev") START=$(grep -c START "$D/$V.ev") DONE=$(grep -c DONE "$D/$V.ev")"
grep -a DONE "$D/$V.ev"

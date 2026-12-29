#!/bin/bash
# run.sh NAME YAML SECS [RESETS]: build YAML (a per-run file like example.yaml) as NAME from TREE, flash it, optionally
# take RESETS 10 s captures from a hardware reset each (NAME-rst<i>.txt, boot and lock behaviour), then capture SECS
# from a reset into NAME-cap.txt (460800). Exits 1 when a reset capture or the main capture fails.
# env: TREE, PORT, PY (default $TREE/venv/bin/python, used by every step), PIO_CORE, BUILD_LOCK
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$(dirname "$D")")
N=${1:?name}; Y=${2:?yaml}; SECS=${3:?seconds}; RESETS=${4:-0}
P=${PORT:?set PORT}; T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; export PY
$PY "$D/port32.py" || exit 1  # keeps acdm32.hpp in step with acdm2.hpp
pkill -f "[s]erial_capture.py $P "
bash "$S/pio_build.sh" compile "$N" "$Y" || exit 1
bash "$S/pio_build.sh" upload "$N" "$Y" "$P" || exit 1
RF=0
for ((i = 1; i <= RESETS; i++)); do
  $PY "$S/serial_capture.py" "$P" 10 "$D/$N-rst$i.txt" --reset --baud 460800 > /dev/null ||
    { echo "reset capture $i failed"; RF=$((RF + 1)); }
done
$PY "$S/serial_capture.py" "$P" "$SECS" "$D/$N-cap.txt" --reset --baud 460800 > /dev/null || { echo "capture failed $N"; exit 1; }
echo "capture done $N: $D/$N-cap.txt, failed reset captures $RF"
[ $RF = 0 ]

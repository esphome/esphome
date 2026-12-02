#!/bin/bash
# phase.sh NAME YAML LABEL OBS_SECONDS REBOOTS: OTA YAML's existing build (built with pio_build.sh compile NAME YAML,
# TREE set) to NAME.local, observe for OBS_SECONDS, summarise per entity, then press Restart REBOOTS times and keep the
# counter lines after each boot. Stops on an OTA failure. env: TREE, PY (python with aioesphomeapi).
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D"); PY=${PY:-python3}
N=$1; Y=$2; L=$3
IP=$("$S/resolve.sh" "$N" 20) || exit 8
PY=$PY "$S/pio_build.sh" upload "$N" "$Y" "$IP" || { echo "OTA FAILED"; exit 9; }
sleep 15
IP=$("$S/resolve.sh" "$N" 60) || { echo "NOT BACK"; exit 8; }
PYTHON=$PY zsh "$D/run_obs.sh" "$IP" "$4" "$L" . > "$L.sum" 2>&1 || { echo "OBSERVE FAILED, see $L.sum"; exit 10; }
head -1 "obs-$L.txt"
$PY "$D/analyze.py" "obs-$L.txt" || { echo "ANALYZE FAILED"; exit 11; }
if [ "$5" -gt 0 ]; then timeout 900 $PY "$D/reboot.py" "$IP" "$5" "reboot-$L.txt" || { echo "REBOOTS FAILED"; exit 12; }; fi
echo PHASE_DONE

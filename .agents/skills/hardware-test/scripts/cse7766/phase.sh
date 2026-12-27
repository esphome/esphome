#!/bin/bash
# phase.sh NAME YAML LABEL OBS_SECONDS REBOOTS: OTA YAML's existing build (built with pio_build.sh compile NAME YAML,
# TREE set) to NAME.local, observe for OBS_SECONDS, summarise per entity, then press Restart REBOOTS times and keep the
# counter lines after each boot. Stops with its own exit code at the first failed step. env: TREE, PY (python with
# aioesphomeapi; the OTA uses $TREE/venv unless PY is set), API_KEY (Noise).
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$D"); UPY=${PY:-}; PY=${PY:-python3}
N=${1:?name}; Y=${2:?yaml}; L=${3:?label}; OBS=${4:?seconds}; R=${5:?reboots}
[[ $OBS =~ ^[0-9]+$ && $R =~ ^[0-9]+$ ]] || { echo "SECONDS and REBOOTS must be numbers"; exit 2; }
IP=$("$S/resolve.sh" "$N" 20) || exit 8
PY=$UPY "$S/pio_build.sh" upload "$N" "$Y" "$IP" || { echo "OTA FAILED"; exit 9; }
sleep 15
IP=$("$S/resolve.sh" "$N" 60) || { echo "NOT BACK"; exit 8; }
PYTHON=$PY zsh "$D/run_obs.sh" "$IP" "$OBS" "$L" . > "$L.sum" 2>&1 || { echo "OBSERVE FAILED, see $L.sum"; exit 10; }
head -1 "obs-$L.txt"
$PY "$D/analyze.py" "obs-$L.txt" || { echo "ANALYZE FAILED"; exit 11; }
if [ "$R" -gt 0 ]; then timeout $((120 + R * 120)) $PY "$D/reboot.py" "$IP" "$R" "reboot-$L.txt" || { echo "REBOOTS FAILED"; exit 12; }; fi
echo PHASE_DONE

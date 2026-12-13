#!/bin/bash
# run.sh LABEL plain|helper|anova: upload central-<kind>.yaml to the central, capture both boards over serial, run
# drive.py (three rounds: connected, after a peripheral restart, after a peripheral-side drop) and ana.py.
# Flash peripheral.yaml to the C3 once first (esphome run --no-logs peripheral.yaml --device $PERI_PORT).
# Copy this directory into a scratch directory with a secrets.yaml (wifi_ssid, wifi_password) and run it there; copy
# ../resolve.sh and ../apiconn.py into the scratch directory's parent, which run.sh uses.
# env: TREE (esphome checkout to build the central from), CEN_PORT and PERI_PORT (serial ports), PERI_BT_MAC (the C3's
# Bluetooth address: base MAC + 2), SC (path to serial_capture.py), PY (checkout python), UPLOAD_SPEED (default
# 115200, which an FTDI bridge such as the M5Stack Atom Lite's needs)
D=$(cd "$(dirname "$0")" && pwd); L=${1:?label}; KIND=${2:?plain, helper or anova}; T=${TREE:?set TREE}
A=${CEN_PORT:?set CEN_PORT}; C=${PERI_PORT:?set PERI_PORT}; M=${PERI_BT_MAC:?set PERI_BT_MAC}; SC=${SC:?set SC}
PY=${PY:-$T/venv/bin/python}; cd "$D" || exit 1
pkill -f "[s]erial_capture.py $A"; pkill -f "[s]erial_capture.py $C"; sleep 1
# a direct `esphome upload`: --upload_speed is an option of the upload command
(cd "$T" && PYTHONUNBUFFERED=1 timeout 900 $PY -m esphome -s name "$L" -s peri_mac "$M" compile "$D/central-$KIND.yaml" &&
  PYTHONUNBUFFERED=1 timeout 300 $PY -m esphome -s name "$L" -s peri_mac "$M" upload "$D/central-$KIND.yaml" \
    --device "$A" --upload_speed "${UPLOAD_SPEED:-115200}") > "$L-upload.log" 2>&1 ||
  { tail -3 "$L-upload.log"; echo "FAIL: build or upload failed"; exit 1; }
$PY "$SC" "$A" 420 "$L-cen.txt" --reset > /dev/null 2>&1 & CA=$!
$PY "$SC" "$C" 420 "$L-peri.txt" > /dev/null 2>&1 & CP=$!
trap 'kill $CA $CP 2>/dev/null' EXIT
sleep 5
CIP=$(bash "$D/../resolve.sh" "$L" 40) || exit 1
PIP=$(bash "$D/../resolve.sh" blwnperi 40) || exit 1
PYTHONPATH="$D/.." $PY "$D/drive.py" "$CIP" "$PIP" "$L-drive.txt" > "$L-drive.err" 2>&1; RC=$?
sleep 5
kill $CA $CP 2>/dev/null; wait 2>/dev/null; trap - EXIT
[ "$RC" = 0 ] || { tail -3 "$L-drive.err"; echo "FAIL: driver rc $RC"; exit 1; }
set -o pipefail; $PY "$D/ana.py" "$L" | tee "$L-ana.txt"

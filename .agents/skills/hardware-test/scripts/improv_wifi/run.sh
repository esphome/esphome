#!/bin/bash
# run.sh NAME [wifidrv.py args...]: compile NAME.yaml from TREE, erase the flash so no network is saved, flash it on
# PORT and run wifidrv.py. Output: out/NAME.raw (holds the credentials, keep it local), out/NAME.raw.ts,
# out/NAME.drv.txt. env: TREE, PORT, SECRETS (wifi_ssid, wifi_password), PY (default $TREE/venv/bin/python),
# OUTN (other output name). ESP chips only (esptool erase).
set -o pipefail
D=$(cd "$(dirname "$0")" && pwd); N=${1:?name}; shift
T=${TREE:?set TREE}; P=${PORT:?set PORT}; S=${SECRETS:?set SECRETS}; PY=${PY:-$T/venv/bin/python}
O=$D/out/${OUTN:-$N}; mkdir -p "$D/out"
echo "== $N $(git -C "$T" rev-parse --short=10 HEAD) $(date +%T)"
TREE=$T PY=$PY "$D/../pio_build.sh" compile "$N" "$D/$N.yaml" || exit 2
"$PY" -m esptool --port "$P" erase_flash > "$O.erase.log" 2>&1 || { echo "erase failed"; tail -3 "$O.erase.log"; exit 2; }
TREE=$T PY=$PY "$D/../pio_build.sh" upload "$N" "$D/$N.yaml" "$P" || exit 2
sleep 1
PYTHONUNBUFFERED=1 timeout 1500 "$PY" "$D/wifidrv.py" "$P" "$O.raw" --secrets "$S" "$@" > "$O.drv.txt" 2>&1
RC=$?; echo "wifidrv rc=$RC"; grep -E "^(RESULT|STATE|SCAN|BOOTS)" "$O.drv.txt"
exit $RC

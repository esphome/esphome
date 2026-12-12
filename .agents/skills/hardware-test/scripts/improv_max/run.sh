#!/bin/bash
# run.sh max|b2b NAME YAML PORT [ROUNDS]: build and upload YAML as NAME from TREE, then per round erase the saved
# network and run improvmax.py (max) or b2b.py once plus two improvmax.py rounds (b2b). Even max rounds use
# --sync-burst. Exits 1 when any run failed.
# env: TREE, PY (default $TREE/venv/bin/python), SECRETS (wifi_ssid/wifi_password,
#      default secrets.yaml next to this script),
#      ERASE_REGION "OFFSET SIZE" of the preferences (default: ESP8266 4 MB 0x3FB000 0x1000, ESP32 nvs 0x390000 0x70000)
W=$(cd "$(dirname "$0")" && pwd); M=$1; N=$2; Y=$3; P=$4; R=${5:-5}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; SEC=${SECRETS:-$W/secrets.yaml}; [[ $SEC = /* ]] || SEC=$PWD/$SEC
[ -r "$SEC" ] || { echo "cannot read secrets file $SEC" >&2; exit 2; }
if grep -q '^esp8266:' "$Y"; then REG=${ERASE_REGION:-0x3FB000 0x1000}; EB=230400
else REG=${ERASE_REGION:-0x390000 0x70000}; EB=460800; fi
O=$W/out-$N; mkdir -p "$O"
TREE=$T PY=$PY "$W/../pio_build.sh" compile "$N" "$Y" || exit 2
TREE=$T PY=$PY "$W/../pio_build.sh" upload "$N" "$Y" "$P" || exit 2
FAILS=0
erase() {
  # shellcheck disable=SC2086
  "$PY" -m esptool --port "$P" --baud $EB erase-region $REG > "$O/erase$1.log" 2>&1 ||
    { echo "erase $1 failed"; tail -3 "$O/erase$1.log"; FAILS=$((FAILS + 1)); }
  sleep 2
}
max() {
  (cd "$W" && "$PY" improvmax.py "$P" "$O/max$1.bin" --secrets "$SEC" --reset $2) > "$O/max$1.txt" 2>&1
  local rc=$?; [ $rc = 0 ] || FAILS=$((FAILS + 1))
  echo "max $1 rc $rc $2: $(tail -1 "$O/max$1.txt")"
}
if [ "$M" = b2b ]; then
  erase 0
  (cd "$W" && "$PY" b2b.py "$P" "$O/b2b.bin" "$R" --settle 12) > "$O/b2b.txt" 2>&1
  RC=$?; [ $RC = 0 ] || FAILS=$((FAILS + 1))
  echo "b2b rc $RC: $(tail -1 "$O/b2b.txt")"
  # IMPROV_GAP=0 on purpose: these rounds check the no-gap path even when the caller exported a gap
  erase 1; IMPROV_GAP=0 max 1 ""; erase 2; IMPROV_GAP=0 max 2 --sync-burst
else
  for i in $(seq 1 "$R"); do
    erase "$i"; SYNC=""; [ $((i % 2)) = 0 ] && SYNC=--sync-burst; max "$i" "$SYNC"
  done
fi
echo "failed runs: $FAILS"
[ $FAILS = 0 ]

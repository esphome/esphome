#!/bin/bash
# run.sh NAME YAML PORT esp|bk|bw BROKER [drive.py options...]: build and flash YAML as NAME (also the MQTT topic
# prefix), capture its serial log for CAPS seconds (default 2400; a full run takes about 25 min on an ESP8266), wait
# for the broker connection and three report lines, then run drive.py against BROKER:18849. Writes run-NAME.txt (the
# capture) and appends to res-NAME.txt (move an old one away before a rerun under the same name). Exits 1 when the
# build, flash, start or drive fails.
# env: TREE (checkout under test), PY (default $TREE/venv/bin/python), LTPY (Python with ltchiptool, bk and bw).
D=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$(dirname "$D")")
PY=${PY:-${TREE:?set TREE}/venv/bin/python}; export PY
N=$1; Y=$2; P=$3; K=$4; B=$5; shift 5
"$S/pio_build.sh" compile "$N" "$Y" -s tp "$N" || exit 1
U=$(dirname "$Y")/.esphome/build/$N/.pioenvs/$N/firmware.uf2
case $K in
  esp) "$S/pio_build.sh" upload "$N" "$Y" "$P" -s tp "$N" || exit 1; CAPF=--reset ;;
  bk) ${LTPY:?set LTPY} "$S/flash_bk72xx.py" flash write -d "$P" "$U" > "$D/$N-flash.log" 2>&1 ||
        { echo "$N flash failed (see $D/$N-flash.log)"; exit 1; }; CAPF=--reset ;;
  bw) ${LTPY:?set LTPY} "$S/flash_rtl87xx_kit.py" flash write -d "$P" "$U" > "$D/$N-flash.log" 2>&1 ||
        { echo "$N flash failed (see $D/$N-flash.log)"; exit 1; }; CAPF=--released ;;
  *) echo "unknown kind $K"; exit 1 ;;
esac
C=$D/run-$N.txt
rm -f "$C"  # the wait below must not match a previous run's lines
$PY "$S/serial_capture.py" "$P" "${CAPS:-2400}" "$C" $CAPF > /dev/null 2>&1 &
CP=$!
trap 'kill $CP 2>/dev/null' EXIT
ok=0
for _ in $(seq 1 90); do
  h=$(grep -ac "HBM T" "$C" 2>/dev/null)
  grep -aq "HBMEV CONNECTED" "$C" 2>/dev/null && [ "${h:-0}" -ge 3 ] && { ok=1; break; }
  sleep 2
done
[ $ok = 1 ] || { echo "$N did not connect to the broker or report"; exit 1; }
$PY "$D/drive.py" "$B" 18849 "$N" "$C" "$D/res-$N.txt" "$@" > /dev/null || { echo "$N drive failed or a probe got no reply (see res-$N.txt)"; exit 1; }
echo "$N done: $(tail -1 "$D/res-$N.txt")"

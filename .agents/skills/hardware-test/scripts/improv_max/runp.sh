#!/bin/bash
# runp.sh NAME ROUNDS: build and upload rp2.yaml as NAME over the USB CDC port, then per round reboot the Pico
# (1200 baud touch, picotool reboot) while improvmax.py listens on the UART0 adapter. rp2.yaml wipes the preferences
# on every boot. Exits 1 when any round failed.
# env: TREE, PY (default $TREE/venv/bin/python), PIO_CORE (as pio_build.sh), CDC (Pico USB port), UART (UART0 adapter port), PICOTOOL, SECRETS
W=$(cd "$(dirname "$0")" && pwd); N=$1; R=${2:-5}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; SEC=${SECRETS:-$W/secrets.yaml}; [[ $SEC = /* ]] || SEC=$PWD/$SEC
[ -r "$SEC" ] || { echo "cannot read secrets file $SEC" >&2; exit 2; }
C=${CDC:?set CDC}; U=${UART:?set UART}
# pio_build.sh installs picotool in the same private PlatformIO core as the build
PT=${PICOTOOL:-${PIO_CORE:-$W/pio}/packages/tool-picotool-rp2040-earlephilhower/picotool}
O=$W/out-$N${TAG:-}; mkdir -p "$O"
TREE=$T PY=$PY "$W/../pio_build.sh" compile "$N" "$W/rp2.yaml" || exit 2
TREE=$T PY=$PY "$W/../pio_build.sh" upload "$N" "$W/rp2.yaml" "$C" || exit 2
FAILS=0
sleep 3
for i in $(seq 1 "$R"); do
  SYNC=""; [ $((i % 2)) = 0 ] && SYNC=--sync-burst
  (cd "$W" && "$PY" improvmax.py "$U" "$O/max$i.bin" --secrets "$SEC" --settle 10 $SYNC) > "$O/max$i.txt" 2>&1 &
  J=$!
  sleep 1
  "$PY" -c "import serial, time; s = serial.Serial('$C', 1200); time.sleep(0.3); s.close()" 2>/dev/null
  for _ in $(seq 20); do "$PT" reboot > /dev/null 2>&1 && break; sleep 0.5; done
  wait $J; RC=$?; [ $RC = 0 ] || FAILS=$((FAILS + 1))
  echo "round $i rc $RC $SYNC: $(tail -1 "$O/max$i.txt")"
  sleep 1
done
echo "failed runs: $FAILS"
[ $FAILS = 0 ]

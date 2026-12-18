#!/bin/bash
# runmq.sh NAME YAML PORT esp|bk|bw|none STEPS [mq.py options]: build YAML as NAME (prefix = NAME), upload it (esp:
# esphome over serial, bk/bw: the LibreTiny kit wrappers, none: keep the image), capture serial from a reset into
# run-NAME.txt, wait for the device on the broker, then run the mq.py STEPS; results in res-NAME.txt. Start mosq.conf
# and mqproxy.py first (see the mqtt recipe). Exits 1 when a build, upload, connect or mq.py fails.
# env: TREE, PY (see ../../pio_build.sh), BROKER (this machine's address; the device connects to the proxy on 18854,
#      mq.py to the broker on 18853), LTPY (LibreTiny penv python, default ~/.platformio/penv/.libretiny/bin/python),
#      CK (capture kind for `none`: esp|bk|bw), CAPS (capture seconds, default 3000).
D=$(cd "$(dirname "$0")" && pwd); S=$(cd "$D/../.." && pwd)
N=${1:?name}; Y=${2:?yaml}; P=${3:?port}; K=${4:?kind}; ST=${5:?steps}; shift 5
PY=${PY:-${TREE:?set TREE}/venv/bin/python}; LTPY=${LTPY:-$HOME/.platformio/penv/.libretiny/bin/python}
H=${BROKER:?set BROKER}
[ -f "$D/mosq.log" ] || { echo "start the broker: mosquitto -c $D/mosq.conf > $D/mosq.log 2>&1"; exit 1; }
# `none` keeps a running device, which may have connected before this run (a BW15 capture does not reset it)
ML=$(($(wc -l < "$D/mosq.log") + 1))
[ "$K" = none ] && { K2=${CK:-esp}; ML=1; } || K2=$K
if [ "$K" != none ]; then
  "$S/pio_build.sh" compile "$N" "$Y" -s broker "$H" || exit 1
  UF2=$(cd "$(dirname "$Y")" && pwd)/.esphome/build/$N/.pioenvs/$N/firmware.uf2
  case $K in
    esp) "$S/pio_build.sh" upload "$N" "$Y" "$P" -s broker "$H" || exit 1 ;;
    bk|bw)
      W=$S/flash_bk72xx.py; [ "$K" = bw ] && W=$S/flash_rtl87xx_kit.py
      ok=0
      for _ in 1 2 3; do  # the BK7238 link fails now and then
        "$LTPY" "$W" flash write -d "$P" "$UF2" > "$D/$N-flash.log" 2>&1 && { ok=1; break; }; sleep 5
      done
      [ $ok = 1 ] || { echo "$N flash failed (see $D/$N-flash.log)"; exit 1; } ;;
  esac
fi
# BK7238: RTS is on CEN, so the capture must release it (--reset pulses it and leaves it released)
case $K2 in esp|bk) CAPF=--reset ;; bw) CAPF=--released ;; esac
"$PY" "$S/serial_capture.py" "$P" "${CAPS:-3000}" "$D/run-$N.txt" $CAPF > "$D/$N-cap.log" 2>&1 &
CP=$!
trap 'kill $CP 2>/dev/null' EXIT
up=0
for i in $(seq 1 90); do
  c=$(tail -n +"$ML" "$D/mosq.log" | grep -ac "New client connected .* as $N-")
  h=$(grep -ac "HBM T" "$D/run-$N.txt" 2>/dev/null)
  [ "${c:-0}" -ge 1 ] && [ "${h:-0}" -ge 2 ] && { up=1; break; }
  kill -0 $CP 2>/dev/null || { echo "$N serial capture exited:"; tail -5 "$D/$N-cap.log"; exit 1; }
  sleep 2
done
[ $up = 1 ] || { echo "$N never showed up on the broker and in the capture"; exit 1; }
echo "$N connected after $((i * 2)) s"
RC=0
"$PY" "$D/mq.py" "$H" 18853 "$N" "$D/run-$N.txt" "$D/res-$N.txt" "$ST" "$@" > "$D/$N-mq.log" 2>&1 ||
  { echo "mq.py failed:"; tail -5 "$D/$N-mq.log"; RC=1; }
echo "$N done: $(tail -1 "$D/res-$N.txt" 2>/dev/null)"
exit $RC

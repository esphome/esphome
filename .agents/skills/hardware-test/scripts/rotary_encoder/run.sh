#!/bin/bash
# run.sh NAME [SECONDS]: build YAML (default NAME.yaml) as NAME from TREE, upload it to PORT and capture one harness
# run from a reset (default 80 s) to NAME-cap.txt; prints the case count and fails on a crash line, a missing case,
# a failed ESP8266 jumper check or a value the reboot changed.
# Compare `grep -ao "RE case=.*"` (no timestamps) of a PR and a dev capture.
# env: TREE (checkout), PORT (serial port), YAML, PY (default $TREE/venv/bin/python)
D=$(cd "$(dirname "$0")" && pwd); N=${1:?name}; S=$D/..; Y=${YAML:-$D/$N.yaml}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}; P=${PORT:?set PORT}
TREE=$T PY=$PY "$S/pio_build.sh" compile "$N" "$Y" || exit 1
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$Y" "$P" || exit 1
sleep 1
"$PY" "$S/serial_capture.py" "$P" "${2:-80}" "$D/$N-cap.txt" --reset > /dev/null 2>&1 || { echo "$N: no capture"; exit 1; }
C=$D/$N-cap.txt; NC=$(grep -a -c "RE case=" "$C"); echo "$NC cases"
grep -aq "RE cases done n=$NC\b" "$C" || { echo "$N: no 'RE cases done n=$NC' (crash or short capture?)"; exit 1; }
# ESP8266 jumper check: a missing jumper leaves the encoder unexercised and both trees print the same flat values
J=$(grep -a -o "RE jumper check [^ ]* [^ ]* [^ ]*" "$C" | tail -1)
[ -z "$J" ] || [ "$J" = "RE jumper check A1B0->10 A0B1->01 A0B0->00" ] || { echo "$N: bad jumpers: $J"; exit 1; }
K=$(grep -a -c -E "Guru|panic|abort|Exception \(|Soft WDT|wdt reset|CRASH DETECTED" "$C")
[ "$K" = 0 ] || { echo "$N: $K crash lines"; exit 1; }
L=$(grep -a -o "RE prereboot value=-*[0-9]* target=[0-9]*" "$C" | tail -1); G=${L##*=}; B=${L#*value=}; B=${B%% *}
R=$(grep -a -o "RE restored value=-*[0-9]*" "$C" | tail -1); R=${R##*=}
# the harness drives a random 30..69 cycles at resolution 1 before the reboot, so a stale saved value cannot match
[ -n "$G" ] && [ "$B" = "$G" ] && [ "$R" = "$B" ] || {
  echo "$N: restore check failed: prereboot '$B' (want '$G') restored '$R'"; exit 1; }

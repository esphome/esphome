#!/bin/bash
# run.sh NAME YAML PORT BAUD [SECS]: upload NAME (already built from TREE with ../../pio_build.sh compile NAME YAML),
# capture SECS (default 480) from a reset into NAME-ser.txt and print the counts. 258 steps at 1.5 s need 480 s.
# env: TREE, PY
C=$(cd "$(dirname "$0")" && pwd); S=$(dirname "$(dirname "$C")"); N=${1:?name}; Y=${2:?yaml}; P=${3:?port}
B=${4:?baud}
pkill -f "[s]erial_capture.py $P "; sleep 1
bash "$S/pio_build.sh" upload "$N" "$Y" "$P" || exit 1
sleep 1
F=$C/$N-ser.txt
rm -f "$F"
${PY:-python3} "$S/serial_capture.py" "$P" "${5:-480}" "$F" --reset --baud "$B" > /dev/null || exit 1
echo "$N marks=$(grep -a -c 'MARK [0-9]' "$F") done=$(grep -a -c 'MARK [0-9]* DONE' "$F")" \
  "raw=$(grep -a -c 'Received Raw' "$F") st=$(grep -a -c '\[st' "$F") boots=$(grep -a -c 'BUILD ' "$F")"

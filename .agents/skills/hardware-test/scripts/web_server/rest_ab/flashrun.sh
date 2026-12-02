#!/bin/bash
# flashrun.sh NAME YAML PORT [rest_ab args]: upload YAML as NAME on PORT, read the address from the boot capture and
# run rest_ab.py twice (r-NAME-1.jsonl, r-NAME-2.jsonl and the matching sse-NAME-N.txt).
# env: TREE, PY, PIO_CORE
D=$(cd "$(dirname "$0")" && pwd); S=$(cd "$D/../.." && pwd)
N=${1:?name}; Y=${2:?yaml}; P=${3:?port}; shift 3
[[ $Y = /* ]] || Y=$PWD/$Y
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
cd "$D" || exit 1
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$Y" "$P" || exit 1
rm -f "cap-$N-boot.txt"
$PY "$S/serial_capture.py" "$P" 30 "cap-$N-boot.txt" > /dev/null 2>&1 || echo "no boot capture: ignore the crash count"
IP=$(grep -a -o 'IP Address: [0-9.]*' "cap-$N-boot.txt" | grep -v 0.0.0.0 | tail -1 | awk '{print $3}')
[ -n "$IP" ] || IP=$("$S/resolve.sh" "$N" 10) || exit 1
echo "$N at $IP, crash lines in the 30 s boot capture: $(cat "cap-$N-boot.txt" 2> /dev/null |
  grep -a -c -E 'Rebooting|Exception|abort|Guru|rst cause')"
sleep 5
for i in 1 2; do $PY -I rest_ab.py "$IP" "r-$N-$i.jsonl" --sse-out "sse-$N-$i.txt" "$@" || exit 1; done

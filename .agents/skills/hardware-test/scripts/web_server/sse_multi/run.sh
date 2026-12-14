#!/bin/bash
# run.sh NAME YAML PORT LABEL: upload YAML as NAME, capture the serial log from a reset, run runall.sh LABEL against the
# device, then print the probe phases (heap, loop stack low mark, allocations) and any stuck-stream or crash line.
# env: TREE, PY, PIO_CORE
D=$(cd "$(dirname "$0")" && pwd); S=$(cd "$D/../.." && pwd)
N=${1:?name}; Y=${2:?yaml}; PORT=${3:?port}; L=${4:?label}
T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
cd "$D" || exit 1
TREE=$T PY=$PY "$S/pio_build.sh" upload "$N" "$Y" "$PORT" || exit 1
$PY "$S/serial_capture.py" "$PORT" 1200 "cap-$L.txt" --reset > "cap-$L.err" 2>&1 &
CAP=$!
sleep 3; H=$("$S/resolve.sh" "$N" 20) || { kill $CAP; exit 1; }
sleep 10
./runall.sh "$L" "$H"
RC=$?
kill -0 $CAP 2> /dev/null && [ -s "cap-$L.txt" ] || { echo "serial capture died, see cap-$L.err"; RC=1; }
kill $CAP 2> /dev/null
python3 probe_phases.py "cap-$L.txt" "runs/$L-phases.txt" || RC=1
LC_ALL=C grep -a -E "Closing stuck|rst cause|Guru|panic|Exception" "cap-$L.txt" | tail -3
LC_ALL=C grep -a -q -E "Guru|panic|Exception \(|WDT|wdt reset|BROWNOUT" "cap-$L.txt" && RC=1
exit $RC

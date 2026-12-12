#!/bin/bash
# run.sh NAME YAML SECONDS: build and flash one of the uart_lp configs from TREE, then capture SECONDS of log from a
# reset to NAME-cap.txt (millisecond timestamps) and the harness and UART lines to NAME-events.txt.
# env: TREE, PY, LP_PORT (the board), BUILD_LOCK (optional, see ../pio_build.sh)
H=$(cd "$(dirname "$0")" && pwd); S=$(cd "$H/.." && pwd)
N=${1:?name}; Y=${2:?yaml}; SECS=${3:-240}
P=${LP_PORT:?set LP_PORT}; T=${TREE:?set TREE}; PY=${PY:-$T/venv/bin/python}
"$S/pio_build.sh" compile "$N" "$Y" || exit 1
"$S/pio_build.sh" upload "$N" "$Y" "$P" || exit 1
sleep 2
$PY "$S/serial_capture.py" "$P" "$SECS" "$H/$N-cap.txt" --reset --ms || exit 1
grep -a -E "lpt|uart|UART|rx flow|assert|abort|Guru|panic|marked FAILED|Backtrace" "$H/$N-cap.txt" |
  grep -a -v "\[V\]" > "$H/$N-events.txt"
wc -l < "$H/$N-events.txt"

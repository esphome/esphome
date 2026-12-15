#!/bin/bash
# runall.sh HOST OUT [soak]: the full flow against one build, or with "soak" 60 quick disable/enable cycles with no
# sound between two heap peeks; driver output appended to OUT. Stops with exit 1 at the first failed phase.
D=$(dirname "$0"); H=$1; O=$2; PY=${PY:-python3}
r() {
  echo "=== $(date +%T) PHASE $*" | tee -a "$O"
  $PY "$D/drv.py" "$H" "$@" >> "$O" 2>&1 || { echo "=== $(date +%T) FAILED $*" | tee -a "$O"; exit 1; }
}
# enabled states persist in flash, so set the starting state first (this phase's REENABLE verdict is not a result)
r press disable_jarvis enable_nabu peek
if [ "$3" = soak ]; then
  r silent 60 0
  r press peek
else
  r baseline 10
  PHRASE="Good morning" r baseline 5
  r cycles 20 200
  r cycles 10 0
  r silent 20 200
  r warm 10 0 play
  r warm 10 300 play
  r switch 3
  r startstop 3
fi
echo "=== $(date +%T) DONE" | tee -a "$O"

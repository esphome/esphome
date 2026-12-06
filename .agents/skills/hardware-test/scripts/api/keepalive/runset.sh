#!/bin/bash
# runset.sh HOST OUTPREFIX MUTE_SECS IDLE_SECS SILENT_SECS [noise]: one idle, one silent (plus a Noise stall with a
# sixth argument) and three mute kaclient.py clients, started 2 to 7 s apart; prints the RESULT, Hello and close lines.
# A probe that exits non-zero is named with its log tail, and the runner then exits 1.
H=$1; O=$2; M=$3; I=$4; S=$5
K=("${PY:-python3}" "$(dirname "$0")/kaclient.py")
TAGS=(); PIDS=()  # indexed arrays: macOS ships bash 3.2
run() { local tag=$1; shift; "${K[@]}" "$H" "$@" > "$O-$tag.txt" 2>&1 & TAGS+=("$tag"); PIDS+=($!); }
run idle idle "$I" idle; sleep 2
run silent silent "$S" silent; sleep 2
if [ -n "$6" ]; then run noise noisestall "$S" noisestall; sleep 2; fi
for k in 1 2 3; do run mute$k mute "$M" mute$k; sleep 7; done
RC=0
for i in "${!PIDS[@]}"; do
  wait "${PIDS[$i]}" || { echo "FAILED ${TAGS[$i]}:"; tail -5 "$O-${TAGS[$i]}.txt"; RC=1; }
done
for t in "${TAGS[@]}"; do grep -a -E "RESULT|HelloResponse|CLOSED" "$O-$t.txt"; done
exit $RC

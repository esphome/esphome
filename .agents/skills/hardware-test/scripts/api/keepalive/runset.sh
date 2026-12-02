#!/bin/bash
# runset.sh HOST OUTPREFIX MUTE_SECS IDLE_SECS SILENT_SECS [noise]: one idle, one silent (plus a Noise stall with a
# sixth argument) and three mute kaclient.py clients, started 2 to 7 s apart; prints the RESULT, Hello and close lines.
H=$1; O=$2; M=$3; I=$4; S=$5
K="${PY:-python3} $(dirname "$0")/kaclient.py"
$K "$H" idle "$I" idle > "$O-idle.txt" 2>&1 & sleep 2
$K "$H" silent "$S" silent > "$O-silent.txt" 2>&1 & sleep 2
if [ -n "$6" ]; then $K "$H" noisestall "$S" noisestall > "$O-noise.txt" 2>&1 & sleep 2; fi
for k in 1 2 3; do $K "$H" mute "$M" mute$k > "$O-mute$k.txt" 2>&1 & sleep 7; done
wait
cat "$O"-*.txt | grep -a -E "RESULT|HelloResponse|CLOSED"

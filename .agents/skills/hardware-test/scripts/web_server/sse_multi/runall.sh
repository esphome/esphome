#!/bin/bash
# runall.sh LABEL HOST: idle 30 s, 1 session 60 s, 3 sessions 300 s (heap and allocation phases), 2x 60 s, late joins,
# a 15 s stall (catch up) and a 45 s stall (closed). Phase marks go to runs/LABEL-phases.txt (wall clock).
cd "$(dirname "$0")" || exit 1
L=${1:?label}; H=${2:?host}; mkdir -p runs; R=runs/$L; P=$R-phases.txt; : > "$P"
mark() { echo "$(date +%H:%M:%S) $*" >> "$P"; }
# sse-common.yaml creates 8 counter entities (six sensors, Mid and Big); env COUNTERS overrides it for another config
M="python3 -I sse_multi.py $H --expect-counters ${COUNTERS:-8}"; F=0
mark idle-start; sleep 30; mark idle-end
mark one-start; $M 60 --sessions 1 --out "$R-one" > /dev/null || F=1; mark one-end
mark three-start; $M 300 --out "$R-five" > /dev/null || F=1; mark three-end
for k in 1 2; do $M 60 --out "$R-step1-$k" > /dev/null || F=1; done; mark step1-done
$M 70 --sessions 2 --late-joins 6 --late-len 8 --out "$R-late" > /dev/null || F=1; mark late-done
$M 70 --rcvbuf 2:2048 --stall 2:15:30 --stall-expect resume --out "$R-stall15" > /dev/null || F=1; mark stall15-done
$M 100 --rcvbuf 2:2048 --stall 2:15:60 --stall-expect close --out "$R-stall45" > /dev/null || F=1; mark stall45-done
echo "$L done"; [ $F = 0 ] || echo "a phase failed"
exit $F

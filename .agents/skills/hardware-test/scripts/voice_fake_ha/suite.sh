#!/bin/bash
# suite.sh NAME: the non-streaming cases in phases, one capture per phase (cap-NAME-<phase>.txt), then an.py on each.
# The streaming and held-TTS cases (full, stopstream, stopend, late, stophdr, latehdr) are run with run.sh directly.
# A failed case does not stop the later phases; the exit code is 1 if any phase or analysis failed.
# env as run.sh (TREE, PORT, API_KEY, PY)
set -o pipefail
cd "$(dirname "$0")"
N=${1:?name}; PY=${PY:-$TREE/venv/bin/python}
rm -f "cap-$N"-?.txt
RC=0
CAPSUF=-a ./run.sh "$N" nevermind:3 fullend:2 stopearly:2 stoptts:2 disc:2 contdisc:2 contdiscmic:2 cut:2 cont
case $? in 0) ;; 2) echo "phase a setup failed (build, upload, resolve or TTS server)"; exit 1 ;; *) RC=1 ;; esac
NOFLASH=1 CAPSUF=-b RUN_END_DELAY=0.5 ./run.sh "$N" fullend:2 stoptts:2 || RC=1
NOFLASH=1 CAPSUF=-c RUN_END_DELAY=0.5 CHAIN_SCRIPT=fullend ./run.sh "$N" chain:2 || RC=1
NOFLASH=1 CAPSUF=-d RUN_END_DELAY=3 ./run.sh "$N" fullend:2 stoptts:2 || RC=1
NOFLASH=1 CAPSUF=-e RUN_END_DELAY=3 CHAIN_SCRIPT=fullend ./run.sh "$N" chain:2 || RC=1
NOFLASH=1 CAPSUF=-f RUN_END_DELAY=0 CHAIN_SCRIPT=fullend ./run.sh "$N" chain:1 || RC=1
for s in a b c d e f; do echo "== $N-$s"; "$PY" an.py "cap-$N-$s.txt" | cut -c1-330 || RC=1; done
exit $RC

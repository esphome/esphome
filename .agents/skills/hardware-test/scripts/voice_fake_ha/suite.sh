#!/bin/bash
# suite.sh NAME: the whole case set in phases, one capture per phase (cap-NAME-<phase>.txt), then an.py on each.
# env as run.sh (TREE, PORT, API_KEY, PY)
cd "$(dirname "$0")" || exit 1
N=${1:?name}; PY=${PY:-$TREE/venv/bin/python}
CAPSUF=-a ./run.sh "$N" nevermind:3 fullend:2 stopearly:2 stoptts:2 disc:2 contdisc:2 contdiscmic:2 cut:2 cont || exit 1
NOFLASH=1 CAPSUF=-b RUN_END_DELAY=0.5 ./run.sh "$N" fullend:2 stoptts:2
NOFLASH=1 CAPSUF=-c RUN_END_DELAY=0.5 CHAIN_SCRIPT=fullend ./run.sh "$N" chain:2
NOFLASH=1 CAPSUF=-d RUN_END_DELAY=3 ./run.sh "$N" fullend:2 stoptts:2
NOFLASH=1 CAPSUF=-e RUN_END_DELAY=3 CHAIN_SCRIPT=fullend ./run.sh "$N" chain:2
NOFLASH=1 CAPSUF=-f RUN_END_DELAY=0 CHAIN_SCRIPT=fullend ./run.sh "$N" chain:1
for s in a b c d e f; do echo "== $N-$s"; "$PY" an.py "cap-$N-$s.txt" | cut -c1-330; done

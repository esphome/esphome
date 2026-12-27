#!/bin/bash
# scen2.sh IP TAG CASES...: handoff cases for the arbitration fixes; each run is marked "CASE <name> <rep>" in TAG-send.txt
IP=$1; TAG=$2; shift 2; L="--log $TAG-send.txt"
S() { timeout --foreground 60 python3 sacn_send.py $IP "$@" $L > /dev/null || { echo "sacn_send failed: $*"; F=1; return 1; }; }
mark() { echo "[$(date +%T)] CASE $1 $2" >> $TAG-send.txt; }
for c in "$@"; do case $c in
c1) for r in 1 2 3 4 5; do mark c1 $r; S 12 --src name=A,cid=02,prio=100,color=255:0:0,stop=5 --src name=B,cid=05,prio=50,color=0:255:0; sleep 3; done ;;
c1b) for p in 0.5 0.417 0.4 0.385; do mark c1b $p; S 25 --src name=A,cid=02,prio=100,color=255:0:0,fps=$p,start=0.5 --src name=B,cid=05,prio=50,color=0:255:0; sleep 3; done ;;
c2) for r in 1 2 3; do mark c2 $r; S 12 --src name=A,cid=02,prio=200,color=255:0:0,start=0.5,stop=8.1,term=1 --src name=B,cid=05,prio=100,color=0:255:0,fps=1,start=0.05 --src name=C,cid=06,prio=50,color=0:0:255; sleep 3; done ;;
c3) for r in 1 2 3 4 5 6; do mark c3 $r; S 12 --src name=A,cid=02,prio=200,color=255:0:0,vary=1,start=0.5,stop=8.1,term=1 --src name=D,cid=03,prio=150,color=255:255:0,vary=1,start=8.2,stop=8.5,term=1 --src name=B,cid=05,prio=100,color=0:255:0,fps=1,start=0.05 --src name=C,cid=06,prio=50,color=0:0:255; sleep 3; done ;;
c4) for r in 1 2 3 4 5 6; do mark c4 $r; S 12 --src name=B,cid=05,prio=100,color=0:255:0,fps=1,start=0.05 --src name=A,cid=02,prio=200,prio2=50,swap=7.15,color=255:0:0,vary=1,start=1,stop=11.5 --src name=C,cid=06,prio=75,color=0:0:255,vary=1,start=8.25,stop=8.55,term=1; sleep 3; done ;;
c5) for r in 1 2; do mark c5 $r; S 17 --src name=A,cid=02,prio=100,color=255:0:0 --src name=Blow,cid=01,prio=100,color=0:255:0,start=3,stop=8,term=1 --src name=Chigh,cid=03,prio=100,color=255:255:0,start=10,stop=15,term=1; sleep 3; done ;;
c1v) for r in 1 2 3 4 5 6; do mark c1 $r; S 12 --src name=A,cid=02,prio=100,color=255:0:0,stop=5,vary=1 --src name=B,cid=05,prio=50,color=0:255:0; sleep 3; done ;;
c2g) for r in 1 2 3 4 5 6; do mark c2 g$r; S 12 --src name=A,cid=02,prio=200,color=255:0:0,start=0.5,stop=8.1,term=1,termgap=0.025 --src name=B,cid=05,prio=100,color=0:255:0,fps=1,start=0.05 --src name=C,cid=06,prio=50,color=0:0:255; sleep 3; done ;;
c2f) for r in 1 2 3 4 5 6; do mark c2 f$r; S 11 --src name=A,cid=02,prio=200,color=255:0:0,vary=1,start=0.5,stop=8.1,term=1,termgap=0.02 --src name=B,cid=05,prio=100,color=0:255:0,fps=2,start=0.05 --src name=C,cid=06,prio=50,color=0:0:255; sleep 3; done ;;
c3f) for r in 1 2 3 4 5 6; do mark c3 f$r; S 14 --src name=A,cid=02,prio=200,color=255:0:0,vary=1,start=0.5,stop=8.1,term=1,termgap=0.02 --src name=D,cid=03,prio=150,color=255:255:0,vary=1,start=8.17,stop=8.27,term=1,termgap=0.02 --src name=B,cid=05,prio=100,color=0:255:0,fps=2,start=0.05 --src name=C,cid=06,prio=50,color=0:0:255; sleep 3; done ;;
c4f) for r in 1 2 3 4 5 6; do mark c4 f$r; S 14 --src name=B,cid=05,prio=100,color=0:255:0,fps=2,start=0.05 --src name=A,cid=02,prio=200,prio2=50,swap=7.15,color=255:0:0,vary=1,start=1,stop=13 --src name=C,cid=06,prio=75,color=0:0:255,vary=1,start=8.2,stop=8.3,term=1,termgap=0.02; sleep 3; done ;;
*) echo "unknown case $c"; F=1 ;;
esac; done
echo "[$(date +%T)] CASE end 0" >> $TAG-send.txt
exit ${F:-0}

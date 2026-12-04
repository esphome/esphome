#!/bin/bash
# scen3.sh IP TAG CASES...: omitted-slot and equal-priority runner-up cases; the o2 stream lasts O2_SECS (default 13,
# 22 for the slow ESP8266 web server)
IP=$1; TAG=$2; shift 2; L="--log $TAG-send.txt"
S() { timeout --foreground 60 python3 sacn_send.py $IP "$@" $L > /dev/null || { echo "sacn_send failed: $*"; F=1; return 1; }; }
mark() { echo "[$(date +%T)] CASE $1 $2" >> $TAG-send.txt; }
ts() { python3 -c 'import time;t=time.time();print(time.strftime("%H:%M:%S",time.localtime(t))+".%03d"%int(t%1*1000))'; }
web() { echo "[$(ts)] WEB $1" >> $TAG-send.txt
  c=$(curl -s -m 5 -d "" -X POST "http://$IP/light/strip/turn_on?$1" -o /dev/null -w "%{http_code}"); echo "$c" >> $TAG-web.txt
  [ "$c" = 200 ] || { echo "[$(ts)] WEB FAIL $c effect=${1#effect=}" >> $TAG-send.txt; F=1; }; }
for c in "$@"; do case $c in
# O1: the winner itself shrinks from 10 to 4 pixels (same CID, sequence continues)
o1) for r in 1 2 3; do mark o1 $r; S 11 --src name=A,cid=02,prio=100,color=255:0:0,stop=5 --src name=A,cid=02,prio=100,color=0:255:0,px=4,seq=230,start=5.05,stop=10,term=1; sleep 3; done ;;
# O2: a 4-pixel winner keeps streaming while the effect is stopped (light set to yellow) and started again
o2) for r in 1 2 3; do mark o2 $r; S $((${O2_SECS:-13} + 1)) --src name=B,cid=05,prio=150,color=0:255:0,px=4,stop=${O2_SECS:-13},term=1 & sleep 4.2; web "effect=None&r=255&g=255&b=0"; sleep 4; web "effect=E1.31"; wait $! || F=1; sleep 3; done ;;
# T1: A 100 goes silent, B 100 (higher CID, 1 packet / 2 s) kept out, C 100 lower CID takes over and terminates,
#     D 50 at 40 fps must stay out until B's next packet; then A comes back and takes over from B
t1) for r in 1 2 3 4 5 6; do mark t1 $r; S 11.5 --src name=A,cid=02,prio=100,color=255:0:0,stop=4.6 --src name=B,cid=05,prio=100,color=0:255:0,fps=0.5,start=0.05 --src name=C,cid=01,prio=100,color=255:255:0,start=6.35,stop=6.45,term=1,termgap=0.02 --src name=D,cid=06,prio=50,color=0:0:255 --src name=A2,cid=02,prio=100,color=255:0:0,start=9,stop=11.5; sleep 3; done ;;
# T2: equal priority, lower CID B takes over from A, goes silent (A back after 2.5 s), returns and terminates (A back at once)
t2) for r in 1 2 3; do mark t2 $r; S 14 --src name=A,cid=05,prio=100,color=255:0:0 --src name=B,cid=02,prio=100,color=0:255:0,start=2,stop=5 --src name=B2,cid=02,prio=100,color=0:255:0,start=9,stop=11,term=1; sleep 3; done ;;
# T3: A goes away while B (equal, lower CID) wins; B terminates; C 50 takes over at once (A's record expired); A comes back
t3) for r in 1 2 3; do mark t3 $r; S 11 --src name=A,cid=05,prio=100,color=255:0:0,stop=3 --src name=B,cid=02,prio=100,color=0:255:0,start=2,stop=6,term=1 --src name=C,cid=06,prio=50,color=0:0:255 --src name=A2,cid=05,prio=100,color=255:0:0,start=8,stop=11; sleep 3; done ;;
*) echo "unknown case $c"; F=1 ;;
esac; done
echo "[$(date +%T)] CASE end 0" >> $TAG-send.txt
exit ${F:-0}

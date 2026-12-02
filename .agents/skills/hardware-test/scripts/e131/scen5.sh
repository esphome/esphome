#!/bin/bash
# scen5.sh IP TAG: requester's case. A 100 (CID 01) wins, B 100 (CID 05) keeps sending at F fps, C 50 at 40 fps.
# A stops at X s by terminate (uT) or silence (uS); B must take over and C must never show.
IP=$1; TAG=$2; L="--log $TAG-send.txt"
S() { timeout 60 python3 sacn_send.py $IP "$@" $L > /dev/null || { echo "sacn_send failed: $*"; F=1; return 1; }; }
mark() { echo "[$(date +%T)] CASE $1 $2" >> $TAG-send.txt; }
for m in T S; do
  [ $m = T ] && TERM=",term=1,termgap=0.02" || TERM=""
  for spec in 0.5:5.0 0.5:5.3 0.5:5.6 0.5:5.9 2:5.2 40:5.0; do F=${spec%:*}; X=${spec#*:}
    D=$(python3 -c "print($X + 6)")
    mark u$m ${F}fps_x$X
    S $D --src name=A,cid=01,prio=100,color=255:0:0,stop=$X$TERM --src name=B,cid=05,prio=100,color=0:255:0,fps=$F,start=0.05 --src name=C,cid=06,prio=50,color=0:0:255
    sleep 3
  done
done
echo "[$(date +%T)] CASE end 0" >> $TAG-send.txt
exit ${F:-0}

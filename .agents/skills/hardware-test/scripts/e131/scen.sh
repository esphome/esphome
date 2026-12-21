#!/bin/bash
# scen.sh IP TAG: runs scenarios S1..S5 against the device, sender log in TAG-send.txt
IP=$1; TAG=$2; S="timeout --foreground 60 python3 sacn_send.py $IP"; L="--log $TAG-send.txt"
echo "[$(date +%T)] S1" >> $TAG-send.txt
$S 32 $L --src name=A,cid=02,prio=100,color=255:0:0 --src name=B,cid=05,prio=150,color=0:255:0,start=5,stop=12 \
  --src name=B2,cid=05,prio=150,color=0:255:0,start=20,stop=27,term=1 > /dev/null || F=1
sleep 4
echo "[$(date +%T)] S2" >> $TAG-send.txt
$S 30 $L --src name=A,cid=02,prio=100,color=255:0:0 --src name=Blow,cid=01,prio=100,color=0:255:0,start=5,stop=14,term=1 \
  --src name=Chigh,cid=03,prio=100,color=255:255:0,start=18,stop=27,term=1 > /dev/null || F=1
sleep 4
echo "[$(date +%T)] S3" >> $TAG-send.txt
$S 22 $L --src name=A,cid=02,prio=100,color=255:0:0,oos=4 --src name=P,cid=04,prio=200,color=0:0:255,preview=1,start=5,stop=15 > /dev/null || F=1
sleep 4
echo "[$(date +%T)] S4" >> $TAG-send.txt
$S 22 $L --src name=A,cid=02,prio=100,color=255:0:0 --src name=B4,cid=05,prio=150,color=0:255:0,px=4,start=5,stop=13,term=1 > /dev/null || F=1
sleep 4
echo "[$(date +%T)] S5" >> $TAG-send.txt
$S 24 $L --src name=A,cid=02,prio=100,color=255:0:0 --src name=Mover,cid=06,prio=200,bad=over,start=5,stop=11 \
  --src name=M0,cid=07,prio=200,bad=count0,start=13,stop=19 > /dev/null || F=1
echo "[$(date +%T)] ENDALL" >> $TAG-send.txt
exit ${F:-0}

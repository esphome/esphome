#!/bin/bash
# curlloop.sh HOST PATH N: N x curl --max-time 1; prints exit-code histogram (28 = timeout, expected for /events).
H=$1; P=$2; N=$3
for i in $(seq 1 $N); do curl -s -o /dev/null --max-time 1 "http://$H$P"; echo $?; done | sort | uniq -c | sed "s|^|CURL $P |"

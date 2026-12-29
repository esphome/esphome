#!/bin/bash
# curlloop.sh HOST PATH N: N x curl --max-time 1; prints a histogram of HTTP status and exit code
# ("200 28" = timeout after the answer, expected for /events; "000 28" = no answer).
H=$1; P=$2; N=$3
for i in $(seq 1 $N); do curl -s -o /dev/null -w '%{http_code} ' --max-time 1 "http://$H$P"; echo $?; done | sort | uniq -c | sed "s|^|CURL $P |"

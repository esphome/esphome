#!/bin/bash
# run12.sh HOST CAPFILE TAG: test 1 (100 x curl --max-time 1 on /events and on /) and test 2 (50 RST closes on /),
# printing the device's last STAT line and the boot/crash counts before and after each test.
H=$1; C=$2; T=$3; D=$(dirname "$0")
st() { echo "$T $1 $(grep -a 'STAT' "$C" | tail -1) boots=$(grep -a -c 'Running through setup' "$C") crash=$(grep -a -c -i 'crash\|hardfault\|panic' "$C")"; }
st pre1; "$D/curlloop.sh" "$H" /events 100; "$D/curlloop.sh" "$H" / 100; sleep 11; st post1
st pre2; python3 "$D/rstkill.py" "$H" 50 / | tail -3; sleep 11; st post2

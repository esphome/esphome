#!/bin/bash
# norm.sh CAP: STEP/TRIG lines from the prime restart up to the soak start, no timestamps/millis/heap/uptime
LC_ALL=C grep -a -E "STEP|TRIG|CHAIN|FIRST|BOOTDONE|REPORT|rst cause|Rebooting|Guru|panic|Exception|abort|wdt" "$1" |
  LC_ALL=C sed -E 's/^\[[0-9:.]+\]//; s/\[[IDWE]\]\[[a-z0-9._]+:[0-9]+\]: //; s/ t=[0-9]+//; s/ heap=[0-9]+//; s/ uptime=[0-9]+//; s/^ +//' |
  awk '/STEP [0-9]+ prime restart/{f=1} /STEP [0-9]+ soak start/{exit} f'

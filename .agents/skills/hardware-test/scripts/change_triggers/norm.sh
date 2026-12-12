#!/bin/bash
# norm.sh CAP: STEP/TRIG lines from the prime restart up to the soak start, no timestamps/millis/heap/uptime.
# The stop-mid step's idle pos depends on timing, so it is masked.
# Exits non-zero when the capture is missing or lacks either marker, so two broken captures never diff clean.
set -o pipefail
LC_ALL=C grep -a -E "STEP|TRIG|CHAIN|FIRST|BOOTDONE|REPORT|rst cause|Rebooting|Guru|panic|Exception|abort|wdt" "$1" |
  LC_ALL=C sed -E 's/^\[[0-9:.]+\]//; s/\[[IDWE]\]\[[a-z0-9._]+:[0-9]+\]: //; s/ t=[0-9]+//; s/ heap=[0-9]+//; s/ uptime=[0-9]+//; s/^ +//' |
  awk '/STEP [0-9]+ prime restart/{f=1} /STEP [0-9]+ soak start/{e=1} /STEP /{m=/stop mid/}
    m && /TRIG blind idle/{sub(/pos=[0-9.]+/, "pos=MID")} f && !e; END{exit !(f && e)}'

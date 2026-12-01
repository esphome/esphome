#!/bin/bash
# norm.sh CAP: fan trigger lines after the prime restart, timestamps and millis stripped.
LC_ALL=C grep -a -E "FTRIG|CHAIN|BOOTDONE|rst cause|Reason:|Restarting device" "$1" |
  LC_ALL=C sed -E 's/^\[[0-9:]+\]//; s/\[[IEW]\]\[[a-z0-9.]+:[0-9]+\]: //; s/ t=[0-9]+//; s/^ +//' |
  awk 'f; /Restarting device/ && !f {f=1}'

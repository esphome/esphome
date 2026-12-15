#!/bin/bash
# flash.sh NAME PORT: write the factory image over USB, then a 40 s boot capture to NAME-boot.txt (env PY)
set -o pipefail
D=$(cd "$(dirname "$0")" && pwd); N=$1; P=$2; PY=${PY:-python3}
timeout 300 "$PY" -m esptool --chip esp32s3 -p "$P" -b 921600 write-flash 0x0 \
  "$D/.esphome/build/$N/build/firmware.factory.bin" 2>&1 | grep -E "verified|rror" || { echo "flash failed"; exit 1; }
timeout 60 "$PY" "$D/../serial_capture.py" "$P" 40 "$D/$N-boot.txt" --reset > /dev/null 2>&1 \
  || { echo "boot capture failed"; exit 1; }
grep -a -E "TONEGEN FAILED|Preferred codec|Source:|IP Address|ESPHome version|Compiled" "$D/$N-boot.txt" | head
grep -aq "TONEGEN FAILED" "$D/$N-boot.txt" && { echo "tone generator failed"; exit 1; }
grep -aq "IP Address" "$D/$N-boot.txt" || { echo "no IP Address in the boot log"; exit 1; }

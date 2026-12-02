#!/bin/bash
# run1.sh NAME [cap.py args]: flash .esphome/build/NAME (run from the config dir), capture until the rescue drops the
# board into the bootloader, then flash the reader and print the record.
set -o pipefail
D=$(cd "$(dirname "$0")/.." && pwd); P=${NRF_PY:-python3}; N=${1:?name}; shift
"$D/tools/flash.sh" ".esphome/build/$N/.pioenvs/$N/firmware.zip" 2>&1 | grep FLASH: || exit 1
$P "$D/tools/cap.py" 200 "run-$N.txt" --until-boot "$@" || { echo "no rescue within 200 s; reader not flashed"; exit 1; }
echo "lines=$(grep -vc '\[cap\]' "run-$N.txt") last: $(grep -v '\[cap\]' "run-$N.txt" | tail -1 | cut -c1-150)"
grep '\[cap\]' "run-$N.txt" | tail -4
"$D/tools/readrec.sh" "run-$N-read.txt" | grep -v "RESCUE tail"

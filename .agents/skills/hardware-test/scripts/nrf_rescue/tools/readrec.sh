#!/bin/bash
# readrec.sh OUT: flash the reader build (READER_ZIP, default the reader.yaml build next to this kit) and print the
# stored rescue record from its log. The board must be in the bootloader or run a `dfu: true` app.
set -o pipefail
D=$(cd "$(dirname "$0")/.." && pwd); P=${NRF_PY:-python3}
Z=${READER_ZIP:-$D/.esphome/build/nrfreader/.pioenvs/nrfreader/firmware.zip}
"$D/tools/flash.sh" "$Z" | grep FLASH: || exit 1
$P "$D/tools/cap.py" 24 "$1"
if ! grep -q "RESCUE rec" "$1"; then
  grep -m1 -o "RESCUE no record.*" "$1" || echo "readrec: no RESCUE report in $1 (port not opened or capture too short)"
  exit 1
fi
awk '/RESCUE rec/{p=1} p&&/RESCUE/{print} /RESCUE end/&&p{exit}' "$1" | sed 's/^.*RESCUE/RESCUE/' |
  grep -v "RESCUE end" | head -80
# the report ends with RESCUE end; without it the capture cut the record short
awk '/RESCUE rec/{p=1} p&&/RESCUE end/{f=1} END{exit !f}' "$1" ||
  { echo "readrec: record cut short (no RESCUE end)"; exit 1; }

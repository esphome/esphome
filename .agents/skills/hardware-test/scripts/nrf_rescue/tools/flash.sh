#!/bin/bash
# flash.sh PKG.zip: serial DFU to the board with USB serial number NRF_SER (a 1200 baud touch first if the app is
# running), adafruit-nrfutil --singlebank, three tries.
# env: NRF_SER (USB serial number), NRF_PY (python with pyserial and adafruit-nrfutil, such as ESPHome's sdk-nrf penv)
D=$(cd "$(dirname "$0")" && pwd); P=${NRF_PY:-python3}; PKG=${1:?package}
: "${NRF_SER:?set NRF_SER}"
[ -f "$PKG" ] || { echo "FLASH: no package $PKG"; exit 2; }
for try in 1 2 3; do
  for _ in $(seq 1 30); do
    read -r port mode < <($P "$D/itsyport.py" any)
    [ -n "$port" ] && break; sleep 1
  done
  [ -z "$port" ] && { echo "FLASH: no board with serial $NRF_SER"; exit 2; }
  if [ "$mode" = app ]; then
    echo "FLASH: app on $port, 1200 baud touch"
    $P -c "import serial,time; s=serial.Serial('$port',1200); time.sleep(0.3); s.close()" 2>&1 | tail -1
    for _ in $(seq 1 20); do sleep 1; read -r port mode < <($P "$D/itsyport.py" boot) && break; done
  fi
  read -r port mode < <($P "$D/itsyport.py" boot) || { echo "FLASH: not in bootloader"; continue; }
  sleep 2
  echo "FLASH: try $try on $port $(date +%T)"
  if $P -m nordicsemi.__main__ dfu serial -pkg "$PKG" -p "$port" -b 115200 --singlebank 2>&1 | tail -3 |
    tee /dev/stderr | grep -q "Device programmed"; then
    echo "FLASH: OK $(date +%T)"; exit 0
  fi
  sleep 3
done
echo "FLASH: FAILED"; exit 1

#!/bin/bash
# ssenorm.sh FILE NAME: SSE extract without keepalive pings and the periodic text sensor, device name replaced
grep -v -e '^ping {"uptime' -e 'Plain Text Sensor","value"' "$1" | sed "s/$2/DEVNAME/g"

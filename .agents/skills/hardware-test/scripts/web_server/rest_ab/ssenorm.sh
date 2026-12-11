#!/bin/bash
# ssenorm.sh FILE NAME: SSE extract without keepalive pings and the periodic text sensor, device name replaced
# where no lowercase letter touches it, as rest_cmp.py does
grep -v -e '^ping {"uptime' -e 'Plain Text Sensor","value"' "$1" | NAME=$2 perl -pe 's/(?<![a-z])\Q$ENV{NAME}\E(?![a-z])/DEVNAME/g'

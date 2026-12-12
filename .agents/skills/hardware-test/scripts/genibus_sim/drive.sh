#!/bin/bash
# drive.sh SIMHOST PHASE...: fault phases against the simulator while mst.txt (the master's serial capture, made with
# serial_capture.py --ms in the current directory) grows. BEGIN/END/CYCLE markers go to phases.txt; ana.py and win.py
# take the marker times as their window.
# PHASE: timeout crc malformed late late2 (one faulty request each), cccd_never cccd_delay (need a new connection),
# dropmid, cycles (10 disconnect + readvertise, 10 restarts without a disconnect).
# env: PY (python with aioesphomeapi), API_KEY when the simulator uses encryption.
D=$(cd "$(dirname "$0")" && pwd)
PY=${PY:-python3}
SIM=${1:?usage: drive.sh SIMHOST PHASE...}; shift
[ -f mst.txt ] || { echo "no mst.txt in $(pwd)"; exit 1; }
CONN='genibus_ble:[0-9]*\].*Connected'
SPEED="'Pump speed' >> [0-9]"
mark() { echo "$(date +%T) $*" | tee -a phases.txt; }
# a phase whose fault was never set is not a result: stop the run
ctl() { "$PY" "$D/simctl.py" "$SIM" "$@" > /dev/null || { mark "ABORT simctl $* failed"; exit 1; }; }
cnt() { grep -a -c "$1" mst.txt; }
# wait until the count of pattern $1 exceeds $2, up to $3 s
waitc() { local s=$SECONDS; until [ "$(cnt "$1")" -gt "$2" ] || [ $((SECONDS - s)) -gt "$3" ]; do sleep 0.5; done; [ "$(cnt "$1")" -gt "$2" ]; }
# wait for the next full poll (speed published)
poll() { waitc "$SPEED" "$(cnt "$SPEED")" "${1:-30}" || mark "WARN no full poll"; }
fault_req() { # mode name
  poll 30; mark "BEGIN $2 (mode $1)"; ctl set_mode mode="$1" count=1; poll 40; poll 40; mark "END $2"; }
fault_conn() { # mode name: needs a new connection
  poll 30; mark "BEGIN $2 (mode $1)"; ctl set_mode mode="$1" count=1
  local c; c=$(cnt "$CONN"); ctl cycle hold_ms=1000
  waitc "$CONN" "$c" 60 || mark "WARN no reconnect"; poll 30; mark "END $2"; }
for ph in "$@"; do
  case $ph in
    timeout) fault_req 1 timeout ;;
    crc) fault_req 2 bad_crc ;;
    malformed) fault_req 3 malformed ;;
    late) fault_req 8 late_reply_1100 ;;
    late2) fault_req 9 late_reply_1350 ;;
    cccd_never) fault_conn 5 cccd_never ;;
    cccd_delay) fault_conn 6 cccd_delay_12s ;;
    dropmid) fault_req 7 drop_mid_reply ;;
    cycles)
      for i in $(seq 1 20); do
        poll 30; c=$(cnt "$CONN")
        if [ "$i" -le 10 ]; then mark "CYCLE $i disconnect+readvertise"; ctl cycle hold_ms=3000
        else mark "CYCLE $i power_cycle"; "$PY" "$D/simctl.py" "$SIM" power_cycle > /dev/null 2>&1; fi  # the restart may cut the reply
        waitc "$CONN" "$c" 90 || mark "WARN cycle $i no reconnect"
        poll 30; mark "CYCLE $i back"
      done ;;
    *) echo "unknown phase $ph"; exit 1 ;;
  esac
done

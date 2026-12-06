# genibus_ble and grundfos_alpha against a simulated pump (esphome#22651, esphome#22652)

- Kit in `scripts/genibus_sim/` (no pump needed): `components/genisim` is a raw Bluedroid GATT server (its own BT
  init, no `esp32_ble`) with service FE5D and the GENI characteristic, Just Works Secure Connections bonding, the CCCD
  write answered by the component, replies split into 8-byte notifications and the ALPHA3 reply frames from the PR's
  unit tests. REQ, REPLY and FAULT lines carry the device millis as `t=`.
- `sim.yaml` runs the simulator on any ESP32 with BLE; its boot log prints `BT address` (base MAC + 2), which goes
  into the master's `geni_sim_mac` secret. `master.yaml` is the genibus_ble + grundfos_alpha master built from the PR
  checkout: 5 s polls, a heap line every 30 s and a 36-byte request every 120 s (checks that it goes out in two writes).
- Faults over API actions (`simctl.py HOST ACTION k=v`): `set_mode mode=N count=C` with 1 no reply, 2 bad CRC,
  3 malformed APDU, 4 reject pairing, 5 CCCD write never confirmed, 6 CCCD confirmed after 12 s, 7 drop mid-reply,
  8/9 late process reply at 1100/1350 ms (count 0 keeps the mode until changed); `cycle hold_ms=N` (disconnect and
  readvertise later), `power_cycle` (restart without a disconnect), `chunk size=N gap_ms=M`, `wipe_bonds`, `stats`.
- Run: capture both boards with `serial_capture.py PORT SECS mst.txt --ms` (master) and `... sim.txt --ms`
  (simulator) in one directory, then from that directory `drive.sh SIMHOST timeout crc malformed late late2
  cccd_never cccd_delay dropmid cycles`. It waits for a full poll (a speed publish) around every fault and writes
  BEGIN/END markers to `phases.txt`. `ana.py START END` counts TX/RX, request errors, connects, publishes (numbers
  and `nan`) and simulator REQ/REPLY/FAULT lines in a window; `win.py START END` merges both logs by time;
  `timing.py` prints, per fault, the device-time gap from the faulted request to the next one.
- Sensor publish lines are `[V][sensor]`, so the master sets `sensor: VERBOSE` under `logger: logs:` to show values.
- The C3 USB Serial/JTAG console batches lines, so capture timestamps on it are good to about 200 ms; take timings
  from the simulator's device millis instead.
- Bluedroid central to a Bluedroid peripheral: about 1 in 5 reconnects fails re-encryption (central `auth fail
  reason=97`) and the next connection pairs again; count it as a stack fact, not a PR failure.

# Haier hOn climate against a simulated air conditioner

Used for [#23021](https://github.com/esphome/esphome/pull/23021) (presets in both control methods) and
[#23024](https://github.com/esphome/esphome/pull/23024) (hvac_action from Big Data, alarm entities). No Haier unit is
needed. `scripts/haier_hon/hon_sim.py` is the air conditioner: it speaks the hOn UART protocol (9600 8N1, `FF FF`
frames, sum8 plus CRC-16/ARC, `FF 55` escaping, matched byte for byte against HaierProtocol's `HaierFrame`) and models
the control, sensor and Big Data blocks. It answers version, device id, status `4D01`, Big Data `4DFE`, alarm status,
management information and network status, applies group (`6001`) and single parameter (`5Dxx`) control, including
sleep `5D1B` that the library's own simulator answers INVALID, and can send an unsolicited `ALARM_STATUS`. Every
received frame is logged decoded, for example `RX CONTROL 5D1B SINGLE SLEEP_MODE=1`.

- **No wiring:** the haier `uart` sits on GPIO1/GPIO3 with `logger: baud_rate: 0`, so the board's own USB bridge is
  the link (a classic ESP32 devkit and a NodeMCU both work); logs and control go over the API. The simulator keeps
  DTR/RTS released and resets the device by pulsing RTS (`--reset`); boot ROM output is skipped by the frame resync.
  `gen.py NAME esp32c3` puts the haier UART on GPIO21/GPIO20 instead, leaving UART0 on the bridge.
- `gen.py NAME esp32|esp8266|esp32c3 [FEATURES]`, run inside the folder, writes `NAME.yaml` with template buttons that
  call `set_control_method()` at run time (one image covers both methods), `DOWN`/`MAX_DOWN` action buttons, a lambda
  `MAX_DOWN`, the vertical airflow select, Big Data sensors and a heap line every 5 s. FEATURES: `eco`, `maxdown`,
  `diag` (hvac_action, alarm_active, active_alarms_text), `filt` (filters on those), `alarmbin`, `hvac`, `nobig`.
- `run.sh NAME PORT presets|diag|boot [options]` (env `TREE`, `PY`) builds `NAME.yaml`, erases the flash, flashes
  it and runs `drive.py`. Erase every time: saved quiet and airflow settings otherwise carry over from the previous build.
  Exit 0 only means no timeout, simulator error or protocol anomaly: the preset, airflow, hvac_action and alarm
  values are not compared, so read them in `rNAME-results.txt`.
- `drive.py` scenarios: `presets` (ECO, BOOST, SLEEP, ECO, NONE in each method, COOL+ECO then OFF or FAN_ONLY with
  NONE, airflow buttons and select, then quiet, fast, sleep and swing flips from the air conditioner side with a 15 s
  watch for command loops), `diag` (13 hvac_action cases from Big Data bits, alarm frames, churn with `--churn-n=`
  and `--churn-gap=`) and `boot` (`--hold=S`). `--boot-alarms=3,17` presets the alarm mask,
  `--first-alarm-unsolicited` sends one right after the device id answer, and `--no-hvac`, `--skip-alarms` and
  `--churn-n=0` shorten runs. `--exact` adds alarm texts of exactly 254, 255 and 256 characters (the "..." edge); use
  `--alarm-gap=12` with `throttle: 10s`.
- Protocol reset: `--reset-case` mutes the simulator until the component logs `Communication timeout, resetting
  protocol` (about 58 s); `--reset-bypass` sends an alarm 48 s into the loss so the reset lands inside a throttle
  window; `--keep-alarms`, `--late=S` and `--repeat-same` (resend every 5 s, like a real unit) cover the reconnect.
  Throttle drops values inside the window, never delays them, and any value that passes restarts the window.

Gotchas:

- A climate command sent before the first status poll is dropped; wait for a real target temperature first.
- The answer to a control frame has no Big Data, so wait for the next `4DFE` poll (about every 15 s) before reading
  `action`. In single parameter mode a preset change is 7 frames, about 2.9 s.
- ESP8266 API logs and states can lag 1 to 3 s, and a weak Wi-Fi link leaves gaps in the API log while the UART keeps
  going: judge such a run by the simulator's counters.
- An unsolicited alarm every 0.4 s starves the status polls and the component resets the protocol after 60 s, on dev
  too. Use a churn gap of 1.2 s or more.
- Found with it: on dev, single parameter SLEEP after BOOST sent no sleep frame and stayed on BOOST.

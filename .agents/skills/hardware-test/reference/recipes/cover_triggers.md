# Cover state triggers

`on_opened`, `on_closed`, `on_opening`, `on_closing` and `on_idle`, used for
[#23274](https://github.com/esphome/esphome/pull/23274) on an ESP8266 and an ESP32-S3. Scripts in
`scripts/cover_triggers/`:

- `gen.py`, run in the folder, writes `cvcommon.yaml`: template cover A with position, tilt and `RESTORE` and a 100 ms
  travel interval at 0.02 per step, a copy cover C, an optimistic assumed-state cover B, a `NO_RESTORE` cover whose
  `on_opened` publishes CLOSING, internal BenchT and BenchN covers, and a
  Bench button that times 10,000 `publish_state(false)` calls with `arch_get_cpu_cycle_count()`. Each per-board file is
  `substitutions:` (name), the platform block and `packages: common: !include cvcommon.yaml`.
- `drive.py HOST OUT [prime|bench|reenter]` drives the covers over the API and writes `OUT-events.txt`;
  `../api_button.py HOST - press Restart` restarts the board; `norm.sh CAP` keeps the trigger lines after the first
  `Restarting device` with timestamps, millis and counters stripped; `bench.py CAP...` prints mean, median, min, max
  and spread per cover and pattern (or per fan).

Flow per build: upload, `prime` (A and B closed) and restart, the main drive, restart again (the restore boot),
`bench`, `reenter`. Compare builds with `diff` of the `norm.sh` output of the serial captures.

Pitfalls:

- API logs and states lag by seconds on the ESP8266, and MQTT publishing three covers at 10 Hz makes it worse: leave
  MQTT out, wait on the reported cover state instead of fixed sleeps, and keep the travel slow so a stop in the middle
  sees a middle state.
- A board's saved cover state carries over between builds (ESP8266 RTC memory survives the upload reset), so prime the
  state and compare from the restore boot after it.
- On dev, an `on_opening` action that republishes the same state recurses until the ESP8266 hardware watchdog resets
  or the S3 crashes; the PR design fires once.
- `cover::state_entered()`, declared inline, was outlined at `-Os`: five calls per publish on the S3, 17 cycles more
  than dev; forcing it inline took the five-trigger overhead from about 170 to about 87 cycles.

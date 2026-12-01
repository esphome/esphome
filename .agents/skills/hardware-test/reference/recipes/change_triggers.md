# Fan, light and cover change triggers in one config

Used for [#23285](https://github.com/esphome/esphome/pull/23285), which moved the fan, light and cover triggers onto
one change detection path, on an ESP8266 and an ESP32-S3. Kit: `scripts/change_triggers/`.

- `chcommon.yaml` (package): a template fan, a PWM monochromatic light and a binary light, a template cover and a
  `NO_RESTORE` cover. Every trigger counts into `ch_cnt[]`. `chhelp.hpp` registers raw state callbacks at `on_boot`
  priority 900 that count the expected runs independently; the Report button prints `cnt/exp` pairs and the free heap.
  `example-esp8266.yaml` and `example-esp32s3.yaml` show the per-board file (name, platform, the PWM output).
- `runf.sh NAME PORT [SOAK_S]` (env `TREE`, `PY`; `RESET=1` on boards whose USB bridge resets the chip) uploads
  `NAME.yaml`, captures the serial log, and runs `drive.py` three times: `prime` and a restart, `main` (47 scripted
  steps covering repeated commands, nested speed changes, transitions, flashes, cover stops and republishes) and a
  restart, then a seeded random `soak` (default 900 s). Every command waits for the echo of a `STEP` mark first, since
  ESP8266 API latency otherwise reorders the lines.
- `norm.sh CAP` keeps the `STEP` and trigger lines from the prime restart up to the soak start, without timestamps,
  millis, heap or uptime, for a `diff` of the PR against a control build. `soakana.py NAME...` compares the soak
  counter deltas with the raw expectations and the driver's own model.

Expected differences that are not bugs:

- Two mismatches on `speedA`/`speedB` in the scripted run: a nested speed 3 set from inside `on_speed_set` makes the
  triggers see 2 then 3, while the raw callback registered after them sees only 3.
- In the soak, the monochromatic `on_turn_on` count is one below the driver model when the light was restored on at
  the soak start (the driver assumes off).

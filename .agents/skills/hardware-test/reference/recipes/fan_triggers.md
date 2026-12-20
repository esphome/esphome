# Fan change triggers

`on_turn_on`, `on_turn_off`, `on_speed_set`, `on_direction_set`, `on_oscillating_set` and `on_preset_set`, used for
[#23280](https://github.com/esphome/esphome/pull/23280) on an ESP8266 and an ESP32-S3. Scripts in
`scripts/fan_triggers/`:

- `gen.py`, run in the folder, writes `fncommon.yaml`: template fan F with all six triggers, an `on_turn_on` that turns
  oscillation on through a nested call, four `on_speed_set` automations (one sets speed 3 when x is 2 and logs x
  afterwards, one logs x after a delay), internal BenchT and BenchN fans and a Bench button that runs 10,000
  `publish_state()` per fan per round. Per-board files include it as a package, as for the cover kit.
- `drive.py HOST OUT [prime|bench]`, `../api_button.py HOST - press Restart`, `norm.sh CAP` (lines after the first
  `Restarting device`) and `../cover_triggers/bench.py CAP...`, as in [`cover_triggers.md`](cover_triggers.md).

Flow per build: upload, `prime` (off, then on at speed 1 forward with oscillation off, then off) and restart, the main
drive, restart, `bench`. The prime must start with off: if the fan is already on, `on_turn_on` does not fire and the
saved oscillation differs between builds, so the restore boots differ. Quote "on" and "off" in `logger.log:`, or YAML
turns them into booleans.

# current_based cover with a simulated motor

Used for [#23028](https://github.com/esphome/esphome/pull/23028) (learn_durations) on an ESP8266 and an ESP32-C3; no
blind or motor is needed. Kit: `scripts/current_based_sim/`.

- `sim.yaml` (package): two optimistic template relays that interlock in their actions, a simulated position
  `p0 + dir * elapsed / travel_ms` (template numbers `sim_open_ms` and `sim_close_ms`, changed over the API to simulate
  wear), two 100 ms template current sensors (0.5 A while a relay is on and the end is not reached, else 0), a
  `Sim mode` number (1 = never any current, 2 = NaN while moving, 3 = +inf while moving), a restart button and
  `flash_write_interval: 5s`. `cover-plain.yaml` holds the cover (`open_duration` and `close_duration`
  substitutions, 20 s in the examples, `max_duration: 40s`), `cover-learn.yaml` extends it with `learn_durations`,
  `cover-learn-hooks.yaml` adds `on_opened`/`on_closed` hooks that log the learned durations, `getters.yaml` the
  duration sensors (PR builds only). `example-esp8266.yaml` and `example-esp32c3.yaml` show the per-board file;
  `-s name X` and `-s open_duration 50s` override per run.
- `drv.py HOST LOG STEP...` (open, close, openfor:S, closefor:S, openrev:S, pos:X, num:obj=val, restart, wait:S, show)
  waits for the cover to leave IDLE before waiting for IDLE, since ESP8266 state updates lag up to 2 s and a command to
  the current position does nothing. `run.sh NAME YAML PORT STEP...` (env `TREE`, `PY`, `EXTRA`) builds, erases the
  flash, uploads, runs the steps, prints the learning lines and exits with the driver's status. Run step lists from
  bash; zsh does not split a variable into words.

Traps found while building it:

- `id(sim_dir) * (millis() - t0)` with an int direction is unsigned math (closing went to 1.0); cast to float.
- Refresh both current sensors (`component.update`) in every relay action, or a reversal reads the previous
  direction's stale current and current_based reports "Malfunction detected" instead of reversing.
- ESP8266 flash writes: count `[preferences:...]: Saving` at DEBUG (one sector erase and write each). The cover's own
  restore state is in RTC memory on the ESP8266 and survives `erase-flash` plus a reset-pin reset, so the cover can boot
  "closed" while the simulation starts at 0.5. ESP32 shows `Writing N items: ... written` for NVS.
- An ESP32-C3 devkit logs on USB-JTAG by default; its UART bridge only shows the ROM `rst:` lines, enough to spot a
  crash reset. Add `logger: hardware_uart: UART0` for full serial logs.
- With `max_duration` set, every end reached was followed by "Max duration reached. Stopping cover." in the same
  loop on dev (an unsigned wrap of `millis()` against the cached loop time), so the stop action ran twice.

Learning checks: a duration is learned only within half to twice the configured one and only for a change over
max(5 %, 1 s), and a rejected end leaves the next travel unlearned. Use a configured 20 s with a 15 s and 14 s
simulation, and interrupted travels at 25 s so each would be plausible and over 1 s off. `num:sim_set_position=0` or
`=100` puts the simulation at an end after a reboot or after a no-current end, so the next travel is a full one. The
hooks also fire on a periodic publish while still moving, as soon as the estimate reaches the end; that is existing
cover behaviour, not learning.

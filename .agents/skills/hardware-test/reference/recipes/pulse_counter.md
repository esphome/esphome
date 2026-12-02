# pulse_counter and hlw8012

## Exact bursts, rates and glitches from a timer (#23373)

`scripts/pulse_counter/`: `pcdrv.hpp` drives a pin mask from a timer (esp_timer on ESP32 variants, timer1 on the
ESP8266). For 10, 100, 1000 and 4000 Hz: 5 s quiet, a burst of exactly 2 x f pulses, 5 s quiet and the total deltas
logged, then a 13 s continuous square wave and the last published rates logged; then 300 glitches of 2 us at 1 ms
and their deltas. Two rounds, then `DONE`. The BOOT, START and DONE lines log free heap; BOOT also logs the size
of `PulseCounterSensor` and `HLW8012Component`.

- `common.yaml`: a_* with the `use_pcnt` default, b_* with `use_pcnt: false`; _r rising only, _b both edges; all with
  `internal_filter: 13us` and a 2 s update interval; hlw8012 with `change_mode_every: 1`; its energy is logged
  as `hlw_cf`, CF pulses (Wh x 3600 / 10.3436 with the default multipliers, rounded).
- `esp32.yaml` (classic ESP32): the counted pins are driven in place; `gpio_set_direction(INPUT_OUTPUT)` after setup
  keeps the PCNT input route and the GPIO interrupt, so no jumpers. `esp32c3.yaml`: no PCNT, so a_* fall back to the
  interrupt counter; same in-place drive, UART0 logger. `esp8266.yaml`: NodeMCU with jumpers GPIO12 -> GPIO14 and
  GPIO13 -> GPIO4 (a_r, a_b); the others are driven in place with Arduino `pinMode(OUTPUT)`, which keeps the
  interrupt type bits.
- `symcheck-hw.yaml`, `symcheck-basic.yaml`, `symcheck-hlw.yaml`: compile only, to check which backend gets linked:
  `nm -C` on the ELF (`.esphome/build/<name>/build/firmware.elf` for an ESP-IDF build) for the Basic/Hw storage
  vtables, `pcnt_new_unit` and `make_storage_`.
- `run.sh NAME` (env `TREE`, `PORT`, `YAML` to build another file as NAME) compiles, uploads, captures 300 s from a
  reset and writes `NAME-events.txt`; exits 1 on a crash line or no `DONE`.

Expected on a working build: burst deltas exactly n (rising) or 2n (both); rates f x 60 or f x 120 per minute within
about 30/min plus 0.05%, as each 2 s update window can catch one pulse more or less and is timed in whole
milliseconds. 2 us glitches: PCNT counts 0; the ESP32 interrupt counter with the 13 us filter counts 1 per glitch in
both modes; on the C3 the interrupt counter counts every edge (300 rising, 600 both), on dev too. In a lambda or an
`includes:` header call `(esphome::millis)()` and friends: the generated main.cpp defines function-like macros for
millis, delay and yield.

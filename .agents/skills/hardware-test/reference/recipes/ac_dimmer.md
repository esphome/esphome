# ac_dimmer

## Zero cross and gate timing loop harness on the ESP8266 (#22912)

No mains needed: a NodeMCU drives its own zero cross and measures its own gate. Files in `scripts/ac_dimmer/`.

- Jumpers: GPIO12 (D6) to GPIO14 (D5) and GPIO13 (D7) to GPIO4 (D2). `esp8266_pwm` at 100 Hz, 5 % on GPIO12 is the
  zero cross (falling edge, a simulated 50 Hz mains) into the dimmer's `zero_cross_pin: GPIO14`; the dimmer's
  `gate_pin: GPIO13` is timestamped on GPIO4.
- `acdm.hpp`: a falling edge interrupt on GPIO12 stamps each crossing and a change interrupt on GPIO4 stamps the gate
  edges; it counts gates per half cycle (missed, doubled, gate still high at a crossing) and compares the start and end
  of each gate with the time computed from the component's formula (RMS compensation, min power 10 %, 10 ms half
  cycle). Noise: from a 20 ms interval it drives GPIO12 high for 5, 50, 300 or 1000 µs, ending 2, 4, 6.5 or 8 ms after
  a real crossing, rotating.
- Sequence (`acd.yaml`): 15 s boot, a clean sweep of 10/25/50/75/100 % (22 s per level, first 2 s not counted), the same
  sweep with noise, then a 50 % hold with a report every 20 s. `run.sh NAME TREE leading_pulse|leading|trailing SECS
  [1]` builds one image per method, captures from a reset, and with `1` sends back to back web_server requests from
  the `HOLD start` log line. `ana.py` prints every window, `ana.py --sum` sums them per phase.
- Arduino's ESP8266 GPIO interrupt dispatch serves lower pin numbers first, so a gate edge on GPIO4 that is pending
  together with a crossing on GPIO12 is counted first. A gate that starts a few µs before the crossing edge it belongs
  to is counted against the previous half cycle; check the gate width before calling it a fault.
- WIN lines (counts) can be lost in the serial log, so missed and doubled counts are lower bounds; the ERR lines carry
  the timing.
- Results: https://github.com/esphome/esphome/pull/22912#issuecomment-7075772948 and
  https://github.com/esphome/esphome/pull/22912#issuecomment-7090987680

## Harness v2: timer generator, ESP8266 and ESP32-C3 (#22912 retests)

Files in `scripts/ac_dimmer/v2/`. Say in every report that the mains zero cross was simulated.

- ESP8266 NodeMCU, same jumpers as above: GPIO12 is the simulated zero cross (falling edge = crossing), GPIO14 the
  dimmer's `zero_cross_pin`, GPIO13 the `gate_pin`, GPIO4 the harness's gate timestamp input (`esp8266.yaml`).
- ESP32-C3 DevKit, no jumper: GPIO4 is both the generator output and the dimmer input (`GPIO_MODE_INPUT_OUTPUT` after
  setup), GPIO7 is the gate output with input enabled and an ANYEDGE interrupt on it (`esp32c3.yaml`). `port32.py`
  generates `acdm32.hpp` from `acdm2.hpp`; `run.sh` reruns it before every build.
- Generator (`acdm2.hpp`): a one-shot timer interrupt that spins on the cycle counter to the exact cycle and writes the
  zero cross pin: a 500 us high pulse ending at the crossing, optional alternating or uniform random jitter, dropped
  crossings, noise in the middle of the half cycle (5 us to 1 ms wide, 2 to 8 ms after the crossing), a 50 us pulse
  ending 1 ms before the crossing, early crossings (470 us early on about 4 %), and GPIO interrupts masked for 0.5, 1
  or 1.5 ms from the crossing (a zero cross interrupt served late; ESP8266 only). Timer (`gen_timer`): CCOMPARE0 when
  the build under test owns timer1 (dev: the waveform generator NMI), timer1 when the build owns CCOMPARE0. `gen_late`
  counts events written more than 3 us late; the reference uses the real write time, so the errors stay correct.
- Measurement: gate edges timestamped against the ideal (unjittered) crossing. Rise error against the component's
  formula (`min_pm`), fall error, gate high at the crossing, gate off after the next ideal crossing (`past`), missed and
  doubled half cycles, gating during drops and re-lock time. With `-DACDM_PEEK` (builds that have the phase-lock store)
  it also logs the lock's period and state through an explicit template instantiation of `&AcDimmer::store_`, which
  works on a `final` class; the field names are those of the PR head.
- Programs (`program` substitution): 0 = sweeps of 10/25/50/75/100 % clean, mid noise, pre noise, +-250 us jitter, 60 Hz
  clean and with jitter, then drops of 1 to 100 half cycles at 50 %, served-late zero cross, a 50 to 60 Hz step without
  a gap, hold; 1 = low levels 4/2/1/0.5 % with `min_power: 0`; 2 = early detector pulses for 4 min with the period
  logged; 3 = long jitter (60 Hz alternating, 50 Hz random, 50 Hz alternating); 4 = acquisition: boot and 12 restarts
  with a wrong first interval W (first three edges at -2W, -W, 0), `ACQ` lines every 100 ms, plus MQTT load
  (`mqtt.yaml`, a broker of your own; its `MQTTLOAD ok= fail=` line every 10 s must show fail=0, counted from the
  first successful publish so the first line can show a lower ok, and ok rising by about 100, else the run had no
  load); 6 = three detector pulses 550 us early then clean, 10 events; 7 = +-250 us
  alternating jitter from the first edge at 2 %, 8 restarts at 50 Hz and 4 at 60 Hz (use `run.sh ... 6` for 6 hardware
  resets first); 8 = gate noise (the gate interrupt writes a 2 us zero cross pulse right after each gate-on) with late
  interrupts (ESP8266 only; the C3 skips them) and dropped crossings at 2 %; 9 = program 8 at 4 %. Programs 10 to 14
  are below. A program the build does not have logs an error and runs nothing.
- A frequency change gets a 30 half cycle gap (a real supply never steps without one), except the explicit step test.
- `example.yaml` is the per-run file (copy it to `run-<name>.yaml`), `run.sh NAME YAML SECS [RESETS]` builds from
  `TREE`, flashes and captures at 460800, `ana.py sum CAPTURE...` prints the per-phase summary. `control.yaml` is the
  no-harness control (esp8266_pwm zero cross, MQTT load).

Gotchas:

- Arduino's GPIO dispatch serves lower pin numbers first: after a GPIO mask the gate edge on GPIO4 is stamped before
  the dimmer's GPIO14 interrupt runs, and a gate edge inside the masked window is stamped late (the trailing rise and
  leading fall during the served-late test are artifacts; use the other edge).
- About one serial line per boot loses its first 64 bytes to 0xFF on UART0; `ana.py` keeps the rest of the line.
- `GPI`, `GPOS` and `GPOC` are ESP8266 only: `port32.py` rewrites the uses it knows (gate read, noise pulse); keep any
  other use inside `#ifdef USE_ESP8266`, or the ESP32 port fails to build.
- A Wi-Fi scan, join or roam on the ESP8266 can stall the main loop for 1.3 s and the maskable generator with it:
  discard windows around `wifi:` scan and connect lines.
- A step from 50 to 60 Hz without a gap is not a mains event; a lock that stays at the old period is not a fault.

Findings worth reusing:

- Alternating +-250 us jitter separates phase-lock designs: one head settled on a wrong half cycle (10,071 us at 50 Hz,
  8,405 us at 60 Hz) and kept it for minutes, on both chips. Log the lock's half cycle (`ACDM_PEEK`) in every report.
- The served-late test shows whether late edges move the gate: at 2 % with `min_power: 0` a design that follows them
  skips every pulse (output dark).
- Acquisition with a wrong first interval shows lock time flicker; `LOCK boot` gives first edge to first gate (69.0 ms
  with a five-edge lock, 48.7 ms after a 30 half cycle gap).
- On dev, MQTT crashes (Exception 4 in the Wi-Fi handshake) showed the harness's own CCOMPARE0 interrupt in the stack,
  so they do not count against dev; `control.yaml` reproduced the PR's original Soft WDT resets on dev without any
  harness interrupt (2 in 6 boots plus 5 min, none on the PR).

## Programs 10 to 14 (#22912)

- 10 (C3): +-250 us alternating jitter at 60 Hz, 4 restarts (30 half cycle gap) at 75 % then 4 at 50 %, three 10 s
  windows each (24 windows per boot). `ana.py j60` prints the mean offset per window and counts early windows.
- 11 (ESP8266): near full brightness. `set_raw()` writes the dimmer's raw 16-bit value through the `ACDM_PEEK` store
  (65534, 65500, 65000), then 99 % and 100 %, 12 s each without and with gate noise, then a 65534 hold with noise.
  `exp_rise=0`, so the rise error is the gate-on time after the ideal crossing. The first hold window after 100 % shows
  1 missed, 1 high and 1 past on every build (the gate was held on for 24 s); ignore it. A build without
  `-DACDM_PEEK` logs an error and runs nothing.
- 12 (ESP8266): zero cross served 0.5 / 1 / 1.5 ms late at 2 % then 50 %, then three 550 us early pulses x10
  (`ana.py early`). Takes about 140 s; capture 150 s.
- 13 (ESP8266): random served-late edges. `rand_late_pct` (20) of crossings get GPIO interrupts masked for a uniform
  800 to 1500 us (`late_inj` counts them), 2 % with `min_power: 0`, 15 windows of 20 s. It counts `after_zc` (gate due
  late in the half cycle that went on after the ideal crossing, or after an early edge that came before it) and prints `RLEV` once per second with any late gate,
  dark or doubled half cycle. `-DACDM_SEED=N` picks the random sequence; run PR and control with the same seeds.
  `ana.py rl` totals a capture. Capture 350 s.
- 14 (C3, `dual.yaml`, `-DACDM_DUAL`): two ac_dimmer outputs on one zero cross pin (`allow_other_uses`), A on GPIO7
  at 50 %, B on GPIO10 (`ACDM_B_LEVEL`, `ACDM_B_MINPM`, `b_min_power`) with its own interrupt; gate noise from both
  gates, jitter, restarts, 60 Hz. `BWIN` lines are B's stats (missed and dbl: half cycles with no or more than one B
  rise; late: a B gate due late in a half cycle that went on after its crossing; its error is measured against
  that half, which also counts as missed); `ana.py win` prints them under each window. The first
  `dualhold` window (60 to 50 Hz with a gap) shows about 27 missed half cycles on every build; ignore it. B at 4 % does
  not separate builds (gate 1.28 ms before the crossing); use 1 %.
- Firmware identity across heads: compare `objdump -d -r` of the ac_dimmer objects (`.pioenvs/<n>/obj/src/esphome/
  components/ac_dimmer/*.o` on ESP8266, `build/esp-idf/src/CMakeFiles/__idf_src.dir/.../ac_dimmer/*.obj` on the C3).
- Results: https://github.com/esphome/esphome/pull/22912#issuecomment-7167754194 and
  https://github.com/esphome/esphome/pull/22912#issuecomment-7168741855. Not following lone late edges leaves the C3 at
  an early resting point (windows at -120 to -224 us mean) but never puts a gate past the crossing.

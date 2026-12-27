# remote_base / remote_receiver

## Loopback on one pin, no IR hardware (#21560 to #21563)

`templates/remote_base/`: `rb-common.yaml` (API action `tx_all`, a dumper registered from `on_boot` through
`register_dumper()` standing in for an external component), `rb-txscript.yaml` (14 `remote_transmitter.transmit_*`
frames with `tx <proto>` log markers), `rb32.tmpl` and `rb66.tmpl` (`@V@` is the build label).
`scripts/remote_base/run.sh LABEL B N` (`TREE`, `P32` or `P66`, `SC` in the environment) writes the run file from the
template, builds and flashes it from `TREE` (`esphome run --no-logs`), finds the IP and runs `rbdrive.py IP N`, which segments the API log by the
markers and prints what each sent frame decoded as.

- ESP32: `remote_transmitter` and two `remote_receiver`s on the same GPIO (`allow_other_uses`), carrier 100%, no
  inversion. RMT reads its own output, every frame decodes. Second receiver `dump: [nec, raw]` shows raw runs only
  where no primary matched.
- ESP8266 before #22453: the transmitter sends the whole frame with interrupts off, so a receiver on the same pin
  sees nothing (from #22453 on it decodes, see below). For older trees, `softtx.hpp`
  bit-bangs frames built with each protocol's `encode()` with interrupts on, and an `interval` sets the pin back to
  OUTPUT after the receiver's setup. Bit-banged NEC decodes as NEC about 2 of 3 times (timing), on every build.
- Dish never decodes in loopback on dev either. Pronto matches every frame, so raw on `dump: all` never prints.
- API log lines can drop under bursts; rerun with more rounds before calling a shortfall.
- `register_dumper()` returns nothing, so the config logs `ext dumper register called`, not whether it stuck. On dev
  the list has a fixed size and a dumper beyond it is dropped with `No dumper slot` (ERROR); judge by that line and by
  `ext dumper saw` counts in the `rbdrive.py` table, which only appear when the dumper is really registered.
  `rbdrive.py` exits 1 when the external dumper saw no frame, so a build that rejects the registration fails the
  drive; set `EXPECT_REGISTER=1` on `run.sh` to also fail the run on any `No dumper slot` line.

Results: https://github.com/esphome/esphome/pull/21563#issuecomment-6381304387

Retest of the moved stack with 5 rounds per build: https://github.com/esphome/esphome/pull/21563#issuecomment-6382075726.
A D1 mini CH340 sometimes fails the 460800 baud upload; esphome retries at 115200 by itself, but a runner that reads
only the last line sees "Failed to upload" first, so rerun before blaming the build.

## ESP8266 transmitter to receiver on the same board (#22453)

- Wire the `remote_transmitter` pin to a `remote_receiver` pin (GPIO12 to GPIO14 on a D1 mini), `inverted: false`.
- Keep the receiver's default `idle`. `idle: 4ms` is shorter than the NEC leader space (4.5 ms), so every frame is
  split and nothing decodes.
- Dev before #22453 sends the whole frame inside one `InterruptLock`, so a receiver on the same chip decodes 0
  frames. That is expected on old builds, not a wiring fault. With locks per edge, 3,692 of 3,695 frames decoded
  under Wi-Fi load.
- Count with `on_nec` matching a counter in the command, and log the counts on an `interval`.
- Without a jumper, put both on GPIO12 with `allow_other_uses: true` and call `pinMode(12, OUTPUT)` before each frame
  (the receiver's setup leaves the shared pin as an input); the receiver's edge interrupt sees the transmitter's own
  output. `scripts/esp8266_lock_load/ir-one-pin.yaml` does this, and its `run.sh` adds Wi-Fi load (see
  [one_wire.md](one_wire.md)). Under load, the build that sends the whole frame in one lock hit a Hardware Watchdog in
  `wDev_ProcessFiq` after 11 minutes.

## Climate IR loopback over the API (#22704 whirlpool, #22709 climate_ir)

- Pattern: one image with a sending climate and a receiving climate (`receiver_id`) per platform on one shared pin, an
  aioesphomeapi script that sends climate calls and reads every climate's state after each step. Several platforms can
  share one receiver; each rejects the others' frames. Scripts in `scripts/climate_ir_loop/`: `drive.py`
  (steps `Name:mode=cool,t=24,fan=low,swing=vertical,preset=eco` or `svc:action?flag=1`), `run.sh NAME PORT [STEPS]`
  with `steps.sh` (prelude and steps), `frames.py NAME` (splits the `dump: raw` lines per step), `compare.py A B
  [TOL] [--flat]` (per step, or with `--flat` the whole sequence timing by timing), `base.yaml` (network, API and
  logger), `c-common.yaml` (Samsung, Friedrich, Siemens IRA211 and Mistral senders and receivers), `esp32-ir.yaml`
  (GPIO27) and `esp8266-ir.yaml` (GPIO12) as one-pin loopback board packages (`pin`, and on the ESP32 `rmt_symbols`
  and `receive_symbols`, are substitutions; the Pronto configs include them too), `c32pr.yaml` (an example run file)
  and `whirlpool-inject-common.yaml` (injected frame actions).
- ESP32-PICO-D4 kit: GPIO4 does not loop back cleanly (every mark reads 162 µs short, a -162 space leads the frame, so
  nothing decodes). GPIO27 gives exact timings (572/553/1659 µs). Try another pin before suspecting the code.
- RMT ends a frame on any level longer than `idle`, mark or space. A whirlpool 14 byte frame ends after a 7,960 µs gap,
  so its decoder needs the trailing idle to be within 25% of that, but the 9 ms header mark must stay below idle:
  `idle: 9500us` works, 8500 cuts the header off.
- Restored climate state changes the first frames (power toggles, Samsung power section): start every run with a
  prelude that puts each sender in a fixed state (every field each sender supports, such as humidity for daikin_arc
  or a fan mode daikin_brc supports), and compare only the frames after it. ESP8266 restore lives in RTC memory, so a
  receiver's state can carry over from the previous image.
- Inject frames a sender cannot produce (an out of range temperature code, a short frame) from an API action lambda with
  `item_bytes<BitTimings>` and `call.perform()`.
- Assigning frames to steps by host timestamps is fragile on the D1 mini (a log line can land after the next step
  starts); compare the whole frame sequence in order instead. Two frames sent back to back (siemens_ira211 power plus
  sync) come out as one dump, and the gap between them varies by up to 1 ms on ESP8266.
- Samsung power frames are 347 timings: an ESP32 receiver needs `rmt_symbols: 384` and `receive_symbols: 384`.

## Protocol A/B with `dump: all` (#22711)

- One button per `transmit_<protocol>` action, one binary sensor and one `on_<protocol>` trigger per protocol, each
  logging a marker; count markers and compare the dumper lines of the dev and PR runs in order. All of nec, dooya,
  nexus, aok and cardin_s438 decode in the ESP32 GPIO27 loopback with the default idle.
- Cardin S438 picks a random seed per frame (`random_uint32()`), so its pronto and cardin lines differ between any two
  runs; compare code and channel only. Each press sends 3 repeats, so its trigger and binary sensor fire 3 times.
- Start the dump extraction at the first `MARK tx` of any protocol: the API lists buttons by name, not config order.
- A Python-only change can still move generated code: diff `src/main.cpp` of the two builds (field order in action
  setters, defaults now written explicitly).

## Large climate frames in the loopback (#22710)

- At 115200 baud the serial log cannot keep up with long `dump: raw` frames (hitachi_ac344 is 691 timings, daikin
  sends 3 frames per command). Lines get lost or merged, frames show up under the wrong step, and the script reads the
  receiver state before it has decoded the frame. Use `logger: baud_rate: 921600`, capture with `--baud 921600`, and
  wait 4 s per step (`BAUD=921600 STEP_S=4 run.sh ...`). A CH340 D1 mini can garble 921600; 460800 carries the long
  frames cleanly there.
- On the classic ESP32 the receiver has no RX ping-pong, so a whole frame has to fit `rmt_symbols`. With a 64 symbol
  transmitter, `rmt_symbols: 448` and `receive_symbols: 448` hold hitachi_ac344.
- Receivers that keep state the frame does not carry (climate_ir_lg swing is a toggle, zhlt01 keeps its preset on
  "none") start each run from restored state, so compare them without those fields or erase the preferences first.

## Whirlpool A/B by hex lines (#22710 retest)

- whirlpool logs every frame at VERBOSE (`Sending:` and `Received:` hex), so on the D1 mini compare those bytes line by
  line instead of raw timings. One image per model (DG11J1-3A, HITACHI_HCRA31NEWH, HISENSE_ARG; "Hisense ARG" is a
  whirlpool model, not its own component). `scripts/climate_ir_loop/whirlpool/`: `cl.yaml` (the model
  as a substitution, combined with `../base.yaml` and `../esp8266-ir.yaml`), `steps.sh`, and `all.sh PORT BASE_TREE PR_TREE`, which builds and runs base then PR per model so the
  board ends on a PR build.
- The HISENSE_ARG receiver reports fan medium for fan_only while the sender says auto (dev too).

## Pronto dump A/B with `dump: all` (#22752)

- Scripts in `scripts/remote_base/pronto/`: `gen.py` writes `gen-common.yaml` (buttons for NEC and raw frames of
  21/41/43/121/245 timings, a soak button with heap logs, a `pronto:` binary sensor), `esp32-ir.yaml` (GPIO27) and
  `d1-ir.yaml` (GPIO12) include it with the board packages from `climate_ir_loop/`, `run.sh NAME TREE YAML PORT BAUD
  ROUNDS` flashes, captures, presses every tx button ROUNDS times and then the soak button with `../press.py`, and
  counts the markers, triggers and `on_press` lines on serial; `extract.py` keeps the dump lines without timestamps
  and source line numbers, `consist.py` checks every dump against the `on_pronto` text, `jit.py` counts frames that
  differ between two runs.
- The received frame ends with the idle gap as an extra timing (`0181` for the 10 ms idle), so a `pronto:` binary sensor
  built from the sent timings needs one more number at the end, or the length check rejects every frame. A 41 timing
  frame is then exactly 230 characters, one full log chunk: a good boundary case.
- ESP32 RMT loopback gives byte-identical Pronto text across builds. The D1 mini edge interrupt moves timings by one
  Pronto unit between any two runs (about half the frames), so compare D1 runs by dump against trigger consistency.
- `dump: all` prints NEC lines between the `on_pronto` trigger output and the Pronto dump; the API binary sensor
  ON/OFF pair can arrive collapsed, so count `on_press` log lines on serial instead.

## Protocol decode A/B on the host, climate fuzz, AEHA/Haier/Mirage loopback (#22773)

- `scripts/remote_base/hostharness/`: a `host:` config (`rbhost.yaml`) with the local `rbtest` component in
  `scripts/remote_base/ext/` (AUTO_LOAD remote_base, `request_protocol()` for every protocol source) and `rbh.hpp` called from `on_boot`; it encodes, mutates, decodes
  and dumps, then `exit(0)`. Run the `program` binary and compare stdout through `scripts/lognorm.py`. The Haier
  and Mirage decoders want one more item after the last mark (the receiver's idle gap): append `-20000` to transmitter
  timings or every clean frame fails.
- AEHA frames longer than 35 bytes decode as their first 35 bytes (the trailer mark equals a bit mark).
- `scripts/climate_ir_fuzz/`: copy `climate_fuzz.hpp` plus the matching `*_fuzz.cpp.example` (as `.cpp`) into
  `tests/components/<climate>/` of each tree (haier_tundra also needs `haier_init.py` as `__init__.py`), run
  `script/cpp_unit_test.py`, diff the `FUZZ` lines. `run()` appends the receiver's idle gap to every frame, and
  `aeha_random()` builds the random frames for the AEHA climates. All tests of one run share one main.cpp: use a macro include guard,
  not `#pragma once`, for a header copied to several test dirs.
- Lambda idiom checks: compile `void f(AEHAData x) { ... }` snippets with `-fsyntax-only -I<host build>/src` and
  `#include "esphome.h"` (format_hex lives in alloc_helpers.h).
- Loopback config `ir-common.yaml` (AEHA 2 to 35 bytes, Haier, Mirage from an API button, `../press.py HOST tx_all:14 ...`;
  the trigger lambdas call `rbh_on_frame()` from `rbh.hpp`, so keep the run file next to it). An ESP32-PICO-D4
  on GPIO27 never decodes 34 or 35 byte AEHA, even with `rmt_symbols: 384`, `buffer_size: 8kb` (dev too); a D1 mini on
  GPIO12 decodes all of them.

## Every dumper over a saved corpus, on the host (#22814)

`scripts/remote_base/dumpall/`: the same `rbtest` component requests every `_PROTOCOL_STEMS` source; `rbh.hpp` needs a
`dumpers.h` that `gen_dumpers.py TREE` writes from the `DECLARE_REMOTE_PROTOCOL(...)` lines of the tree (plus Pronto,
RCSwitch, ABBWelcome; Raw only when nothing matched). Encoders that randomise (Cardin S438 picks a random seed) make two builds see
different inputs: run once with `RBH_CORPUS=<file>` to write the corpus, then replay that file on both builds.
Merge back-to-back marks or spaces before decoding (Drayton never decodes otherwise). Nudging a quarter of all
timings to the tolerance edges proves nothing (the frame fails elsewhere): put only the sync mark at lo-1, lo, hi,
hi+1 and keep the rest exact; that variant caught a planted `< max` in 1,000 decodes per protocol.
`cmp.sh` compares the DEBUG and VERBOSE outputs (`rbhost.yaml` built with `-s level DEBUG` and `-s level VERBOSE`)
through `scripts/lognorm.py`.
- Loopback with `dump: all` (`ir-common.yaml`, `../press.py HOST tx_all:9 tx_all:9 verbose tx_all:9 debug`): Beo4 never decodes on one pin (needs its carrier) and
  Drayton's channel/command form has no checksum; compare decoded lines, raw and Pronto timings jitter between runs.
- `cc-common.yaml`: an ESP32-C3 with a CC1101 in async OOK at 433.92 MHz, GDO0 into remote_receiver, for the RF
  dumpers on real air (a quiet band gives only a few Pronto dumps a minute and no protocol hits).

## Climate IR code tables, serial only (#23338)

`scripts/climate_ir_loop/tables/`: `gen.py` writes `cir-common.yaml` with 10 sender/receiver climate pairs (emmeti,
fujitsu_general, haier_tundra, islandaire, panasonic_ir JKE and CKP, toshiba GENERIC, SEIYA, RAS-B10N3KV2 and
RAS-25J2KVSG-ND) and an `on_boot` script that steps every mode and fan mode with `climate.control`, logging
`MARK nnn` before each step, then sends hand-built frames from `inj.hpp` (Toshiba generic speeds 2 and 4, unknown mode
and fan codes, the Islandaire alternative low fan, timer flag, unknown fan, rejected modes). No Wi-Fi or API: all of
it is in the serial log. Build `esp32.yaml` or `esp8266.yaml` with `../../pio_build.sh compile NAME YAML` per tree, then
`run.sh NAME YAML PORT BAUD [SECS]` and `ana.py A B TOL`, which joins split frames per MARK, drops gaps over 9 ms,
compares timings within TOL and each climate's published states in order; it exits 1 when a run has no `MARK DONE`
or no raw frames, or on a frame or sequence difference.

- The receivers send through a second transmitter (`irtx2` on a spare pin): haier_tundra rejects two climates with
  the same transmitter.
- Quote `mode: "OFF"` and `swing_mode: "OFF"` in generated `climate.control`, or YAML turns them into booleans.
- 258 steps at 1.5 s need a 480 s capture; at 430 s the last injected frames were cut off.
- Panasonic CKP power is a toggle, and the receiver's on/off state comes from the state restored from the previous
  image, so its on/off phase can be inverted between two runs (all states inverted, fan identical). Run the build
  under test twice in a row, or compare that receiver against a run that started from the same previous image.
- ESP32 with the default 10 ms idle: the Panasonic two-packet frame ends at the gap between packets and the receiver
  catches only one mark of the second packet, so panasonic_ir never decodes (dev too). `idle: 15ms` keeps both packets
  in one frame (439 items fit `receive_symbols: 384`).
- A one-pin loopback on an ESP32 gives exact timings (0 µs deviation between builds). Boards with an FTDI USB bridge
  such as the M5Stack Atom Lite only work at 115200: esptool reads fail at 230400 and up, and logs at 460800 or 921600
  arrive as garbage, so `esp32.yaml` logs at 115200.

## New protocol loopback, serial only (#23368, Denon)

`scripts/remote_base/denon/gen.py OUTDIR` writes `dn32p`/`dn32d` (ESP32, GPIO27) and `dn66p`/`dn66d` (D1 mini,
GPIO12) one-pin loopback configs with no Wi-Fi: an `on_boot` sequence logs `MARK <case>` before each press and `DONE`
at the end. The `p` builds use `transmit_denon`, `on_denon` and a binary sensor; the `d` builds send only Pronto and
raw frames built from the published format, so they also run on a tree without the protocol.
`scripts/remote_base/genrun.sh denon NAME PORT BAUD [SECS]` writes the configs into `denon/out/`, flashes NAME with
`pio_build.sh`, captures with `serial_capture.py --reset` and runs `ana.py`, which counts decoder lines, triggers and
binary sensor edges per case and classifies every raw frame (`ana.py SERIAL rep` limits the timing statistics to the
cases starting with `rep`; `genrun.sh` passes `--build p` or `d` from the last letter of NAME, so a `p` build without
`denon aAcC` cases fails). `range-check.tmpl` (`@A@`, `@C@`) is the out-of-range config check: fill in a bad address
or command and `esphome config` must reject it. Adapt `classify()` and the cases for another protocol.

- Several ESP32 receivers on one pin each print their own `Received X` line: count the protocol's trigger on the
  `dump: [proto]` receiver to get one number per press.
- A gap between frames longer than the 10 ms idle: an extra ESP32 receiver with `idle: 50ms`,
  `clock_resolution: 500000` (the classic ESP32 idle limit is 32767 ticks) and an `on_raw` lambda gets both frames and
  the gap in one buffer. On the ESP8266 the trailing space of the first frame in `on_raw` is the gap.
- ESP32 RMT misses a frame that starts 10 ms after the previous one ends (default idle 10 ms; the next receive is
  armed from the main loop), with `transmit_raw` on dev too. The D1 mini catches it.
- `transmit_pronto` rounds the Pronto unit down to whole µs (26 µs at 0x6D), so published codes go out about 1 % short.
- rc_switch's dumper prints `RCSwitch Raw` for frames with long runs of short spaces (Denon 0/0, 0/255), on dev too.

## KeeLoq / Jarolift frames from the protocol, serial only (#20928)

`scripts/remote_base/keeloq/gen.py OUTDIR` writes `kq32p`/`kq32d` (M5Stack Atom Lite, GPIO25, three receivers:
`dump: [keeloq]` at the default tolerance, 40 % tolerance, `dump: all`) and `kq66p`/`kq66d` (Adafruit HUZZAH ESP8266,
GPIO13 one-pin loopback, one `dump: all` receiver), plus `frames.txt`. Frames are built from the HCS301 and Jarolift
timings, not with the component's encoder (except the `transmit_keeloq` cases), and other protocols are sent after
them to catch false KeeLoq decodes. `genrun.sh keeloq NAME PORT BAUD [SECS]` runs it like the Denon kit (the Atom
logs at 115200); `ana.py` prints frames sent and `TRIG <rx>` lines per case with the decoded fields.

- Boards with an FTDI USB bridge such as the Atom Lite only work at 115200 (see above).
- A percentage tolerance of 1/3 or more makes the 380 and 760 µs windows overlap; at 55 % every 1 bit (380 µs mark)
  matches the 2-TE test first and nothing decodes. 40 % still decodes and gives a 456 to 532 µs band where a mark is
  both a preamble pulse and a leading burst (the case the PR's `!peek_mark` guard is for).
- The burst skip is only considered when the capture has 158+ items; a plain 66-bit HCS frame has 156, so a guard
  test needs a longer frame (the 72-bit Jarolift word at HCS timing, `tdef380_lead500`).
- Jarolift frames have 13 preamble marks, so skipping one still leaves a valid preamble.

## Fujitsu reference encoder A/B (#23423)

`scripts/climate_ir_loop/fujitsu/`: TX-only and RX climates per model on the D1 mini one-pin loopback
(`../esp8266-ir.yaml`), plus an `inject` API action that replays an `int[]` frame with the component's timings. Every
frame is dumped raw on serial (460800) and decoded on the host.

- `fujitsu_ref.py`: Python port of IRremoteESP8266 IRFujitsuAC (ARRAH2E and ARREW4E long codes, util codes, getTemp,
  checksum) with a self check against the handset captures in the PR (`python3 fujitsu_ref.py`); `raw_to_bytes()`
  decodes a raw dump.
- `steps.py`: TX sweep per model (temperatures in the model's step, 5 modes at 4 temperatures, 5 fans, 4 swings,
  fractional and out of range targets, OFF then on again) and RX injects (both models, util OFF, handset captures, the
  Fahrenheit flag frame, an ARRAH2E quarter-degree field). 171 steps per PR run, 104 on the base build.
- `pr.yaml` (A = ARRAH2E and E = ARREW4E, TX and RX) and `base.yaml` (A only, for a build without `model:`).
  `run.sh RUN PORT pr|base [FILTER]` captures the serial log from a reset and runs `drive.py`, which waits for the
  receiver entity's state update after each step instead of a fixed sleep. `analyze.py RUN.jsonl [BASE.jsonl]`
  checks TX bytes against the reference, RX states against the reference decode (same model and cross model) and,
  with a base run, the ARRAH2E frames and states step by step. The Fahrenheit flag frame is expected in Celsius at
  0.5 steps (86 °F gives 30.0; 29.0 means the flag was ignored, which `fujitsu_general` does today, so `analyze.py`
  prints that exact state as a known gap and does not fail on it). It exits 1 on a TX, inject or same-model RX
  mismatch, an A RX wait timeout in either run or an unfinished or empty drive; cross-model RX and the base
  differences are informational.
- Do not stream raw dumps over the API log on ESP8266: climate states arrive seconds late (`run.sh` sets `NOLOG=1`).
- IRremote's ARREW4E encoder leaves byte 14 at 0x00 (it sets the 0x20 bit only for ARRAH2E and friends); the real
  ARREW4E handset sends 0x20, and ESPHome sends 0x20 for both models. The analysis compares with 0x20 and reports the
  strict IRremote count separately.

## Gree YAA1FB8 and iFeel loopback (#23500)

`scripts/climate_ir_loop/gree/`: Gree climates on the D1 mini one-pin loopback (`../esp8266-ir.yaml`) with a 6 KB
receive buffer. Every capture is dumped raw on serial (460800) and decoded on the host. The `mark` API action logs
`STEP i` before each step, so captures are matched to steps by serial order, not by time, and `on_raw` logs the device
millis of each capture, which gives the iFeel report intervals. `inject_raw` replays an `int[]` of raw timings.

- `gree_ref.py`: YAA1FB8 reference encoder (IRremoteESP8266 GreeProtocol field layout; IRremote has no YAA1FB8 model,
  so byte 5, the second message and the iFeel report follow the remote captures in the PR), the component's exact
  timings, and `decode_raw()` (Gree frames, iFeel reports, long gaps).
- Configs: `pr.yaml` (all nine other models TX, five RX, and the YAA1FB8 TX, iFeel TX with 30 s reports from a template
  room sensor, RX and feature switches, 250 ms idle so a command, its two follow-up messages and the report 200 ms
  later land in one capture), `short.yaml` (the same with a 30 ms idle, messages captured one by one) and `base.yaml`
  (the other models only, for a build without YAA1FB8). `yaa.yaml` also has a `YI Warning` binary sensor on
  `status_has_warning()` of the iFeel climate.
- `run.sh RUN PORT PLAN [FILTER]` captures the serial log from a reset and runs `drive.py`. Plans (`steps.py`): `pr`
  (YAA1FB8 TX sweep of modes, 6 fans, swing, temperatures, sleep, feature switches and off; long-idle RX injects of
  good and bad second and third messages; the other models' TX; the iFeel phase with room values 21.4, 0.3, 63.2,
  49.6, NaN and 19.5, then off), `warn` (YAA1FB8 TX and the warning phase: NaN while on gives one warning, the next
  report clears it, off with NaN stays quiet, off clears a set warning at the next interval), `short` (RX injects for
  `short.yaml`) and `base`.
- `analyze.py RUN [BASE_RUN]` prints per step the decoded captures, the Y RX state and inject verdict, YAA1FB8 TX
  against `gree_ref` (bytes and the largest deviation from the exact timings), the 40 ms and 200 ms gaps, the
  standalone report intervals and the warnings (read these; they are not checked); with a base run it compares bytes
  and RX states step by step. It exits 1 on a TX mismatch, a failed inject, a comparison difference or an unfinished
  drive.
- `host/zz_dump_test.cpp`: copy into `tests/components/gree/` and run `GREE_DUMP=out.txt script/cpp_unit_test.py
  gree` in each tree: exact `transmit_state()` timings for 10 models x 6 modes x 5 temperatures x 6 fans x 4 swings x
  2 presets x 5 feature sets (plus YAA1FB8 iFeel rooms), and every model's receive of each, whole and split at 30 ms.
  `cmp` the dumps between trees, then delete the copy. `checkref.py out.txt` checks `gree_ref` against every YAA1FB8
  line; `host/txbytes.py out.txt [FILTER]` prints the TX bytes.
- The ESP8266 loopback measures the 40 ms and 200 ms gaps to within 1 µs.
- The YAA1FB8 RX climate also accepts the other legacy models' single frames (shared legacy decoder), so wait on the
  RX entity you mean.
- A climate_ir platform's warning logs as `climate_ir set Warning flag`, not under the platform's tag.
- Entity state (the preset too) restores across reflashes of builds with the same entity names, so A/B steps set
  every field they compare; the first YAA1FB8 and iFeel steps and the other-model steps pin `preset: none`, and the
  feature switches boot to fixed states (Light on, the rest off).

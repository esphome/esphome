# logger on_message triggers and the per-line dispatch cost

Used for [#23277](https://github.com/esphome/esphome/pull/23277) on an ESP8266 and a classic ESP32. Kit:
`scripts/logger_on_message/`; per-board files include `lgfunc.yaml` or `lgbench.yaml` as a package.

Functional (`lgfunc.yaml` with `lghelp.hpp`, `runf.sh NAME PORT`, driver `drive.py`):

- A WARN `on_message` counts a target tag against other tags; an ERROR `on_message` with `delay: 1s` prints the tag and
  message.
- A line logged inside the callback is dropped by the logger's recursion guard, so count in globals and print from a
  Report button.
- Stack tag case: a `noinline` helper logs with a `volatile char[16]` tag and scribbles over it afterwards. The ESP8266
  copies the tag (prints right); the ESP32 passes the pointer through (dangling, prints garbage on dev too).
- A second ERROR during the delay: DelayAction keeps both runs. On the ESP8266 both print the second tag (one copy per
  automation), on the ESP32 each its own. `message` after a delay is the logger buffer, so the last line.
- A 300 line burst at 115200 baud triggers one `component took a long time` WARN, counted as an extra "other".
- Judge counts on the serial capture; ESP8266 API log delivery can lose a Report line during bursts.

Benchmark (`lgbench.yaml`, `runb.sh NAME PORT BOOTS`, `bench.py`, `ana.py NAME...`):

- The per-board file sets `logger: baud_rate: 0` and counts in `hits`; drop `on_message` for the baseline build:

  ```yaml
  substitutions: {name: lgb8266}
  esp8266: {board: d1_mini}
  logger:
    baud_rate: 0
    on_message:
      - level: WARN
        then:
          - lambda: id(hits) += 1;
  packages: {bench: !include lgbench.yaml}
  ```

- The driver connects without a log subscription, presses Bench (10,000 INFO lines, 10,000
  WARN lines and an empty loop, seven times), then subscribes and presses Report. Cycles come from the CPU cycle counter.
- ESP8266 counts are steady within a boot but sit on one of two levels per boot (about 17 cycles per line apart, also on
  byte-identical builds), and the first boot after a serial flash is about 3.5 % faster again. Compare only boots after
  an adapter reset, three per build; `runb.sh` resets through the adapter before each round.
- Rough scale from that run, in cycles per line: ESP8266 at 80 MHz about 470 with no `on_message`, about 490 to 500
  for a filtered line and 590 to 670 for a matched one; ESP32 at 240 MHz about 730, 770 and 780 to 910.

# display

## Recording fake display for image and color changes (#23229, #23226)

No panel needed: `scripts/display_recorder/components/recdisp/` is a 64x64 `display` platform that stores every
`draw_pixel_at()` color in RAM. `report()` logs a summary per scene (pixels drawn, pixels with a nonzero white
channel, SSD1306 style "on" pixels, gray4 histogram) and the RRGGBBWW rows of a region; `dump_get_pixel()`
logs what `Image::get_pixel()` returns; `level()` logs the gray4 level of a color; `time()` runs a draw 21 times and
logs min, median and max in microseconds.

- `mkimg.py` writes the test images into the current directory; `scene-common.yaml` (package, see its header)
  draws every image type and transparency, alpha images with explicit on and off colors, fills and anti-aliased
  text, then logs `DONE`. It builds for ESP8266, ESP32 and `host:` alike, so one capture per platform covers both
  the per-pixel path and the bulk path.
- `ana.py CAPTURE VARIANT PLATFORM` recomputes each scene on the host from the logged `get_pixel()` rows and the
  PNGs and prints `ALL_OK=True` when every pixel, histogram and summary matches. Its `expect()` rules encode what
  #23229 and #23226 changed; rewrite them for another change. Fills are checked by gray4 level only, text is printed.
- An `L` mode PNG with `type: GRAYSCALE` is read as alpha only; save test PNGs as RGB (mkimg.py does).
- The ESP8266 logger at 460800 with `tx_buffer_size: 1024` keeps up with the row dumps; at 115200 lines are lost.
- On a `host:` build the RGB565 scene shows channel values one count off the `get_pixel()` rows in about a quarter
  of the pixels (the bulk path rounds differently); PLATFORM `host` allows that, the other scenes match exactly.

## e-paper controller simulator on fake SPI pins (#23693)

No panel needed: `scripts/epaper_sticky_sim/stsim.hpp` plays a reTerminal Sticky controller (SSD1677 as v1, SSD2677
as v2) inside one ESP32-S3. `common.yaml` puts `epaper_spi` on a software SPI bus; an `on_boot` priority 1001 lambda
(before the bus at 1000 and the display at 400) swaps the bus clock, MOSI and MISO pins and the display's CS, DC and
reset pins for fake pins. The bit-bang delegate reads MISO once per bit, so the fake MISO pin clocks each MOSI bit
into the model. Every command group (DC low byte plus its data, across chip-select windows) is logged as a `TX` line
with its length, an FNV-1a hash and the first 8 bytes, and a command sent while the simulated chip is busy counts as
a violation.

- The busy line is a real pad (GPIO11) that the model drives, so the driver reads it through its own GPIO pin and
  any inversion it sets applies. Drive the pad at once on each chip-select release and reset edge, not only from the
  200 µs timer: with the timer alone the driver can read "idle" right after a command and the run shows false
  violations.
- `modes` in `example.yaml` lists the boot cases, one digit each (v1, v2, busy stuck high or low, floating, a v1
  that stays busy 25 ms after reset); the case index sits in `RTC_NOINIT` memory and survives `esp_restart()`.
  Each case runs six updates (full, partial, partial, unchanged frame, requested full, partial) and ends with a
  `CASEDONE` line with the counters. A step gives up after 130 s, past the driver's 120 s busy timeout;
  `fails` counts a step that gave up, one the driver abandoned at 120 s, and one (other than the unchanged frame)
  that sent no commands, as after a failed display setup.
- Expected with #23693 (by mode digit): mode 1 ends with `fails 0 viol 2` and `PICKED version 1`, mode 2 with
  `fails 0 viol 0` and `PICKED version 2`. The two v1 violations are the SSD1677 software reset (0x12) the driver
  sends right after releasing reset, inside the model's assumed 1 ms of busy; dev counts the same two, so compare
  against dev, not 0.
  Modes 3, 4, 5 and 7 count no violations (only modes 1, 2 and 6 do). Stuck high (3) and floating with pull-up (7)
  read as v2, whose inverted busy then reads idle, so no waits; stuck low (4) and floating (5) read as v1; all four
  end `fails 0`. Mode 6 is still busy at the 20 ms detection read, is taken for v2 and fails with 120 s busy
  timeouts; it also counts violations (`viol` above 0 is expected), since the inverted busy reads idle while the
  model is still in its reset busy time.
  On an older tree the model only speaks v1 (set `version_expr: "-1"`), and mode 2 fails with busy timeouts.
- `txcmp.py RUN_A CASE_A RUN_B CASE_B` compares one case's command groups between two captures, for example the
  detecting model against the separate v1 or v2 model on a tree from before #23693. `CASE_A` and `CASE_B` are the
  0-based positions in `modes` that the `CASE <index> mode <digit>` line prints, not the mode digit. It exits with
  an error when a case never reached `CASEDONE` or its `TX` sequence numbers do not run from 0 to the `tx` count in
  `CASEDONE` (lost log lines).
- `lvadd.yaml` adds LVGL with `update_when_display_idle: true` and counts draws that start while the display is
  updating or the simulated chip is busy (must stay 0).
- `epaper_spi`'s `clear()` fills white (`COLOR_ON`), so the test lambda draws with `COLOR_OFF`; otherwise every
  frame hashes the same and partial updates are skipped as "Frame unchanged".

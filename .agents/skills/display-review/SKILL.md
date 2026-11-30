---
name: display-review
description: Review guidance for ESPHome display pull requests. Use this when reviewing a PR that adds or changes a display driver or model (mipi_spi, mipi_rgb, mipi_dsi, epaper_spi and other display platforms), LVGL, a touchscreen driver, or font and image handling, to check it against the display maintainers' conventions for models, init sequences, transforms, schema and testing.
---

# Reviewing ESPHome display pull requests

Use this with the `code-review` skill, which covers the general rules; this one adds what display maintainers
ask for again and again. Testing a panel with a camera is in the `display-test` skill.

How the mipi models work (`esphome/components/mipi/__init__.py`): `DriverChip("CHIP", ...)` defines a
controller with its native size, and `CHIP.extend("BOARD", ...)` defines a board or panel on it. Offsets and pads
are derived from the native size. Where they apply, `get_sequence()` adds SWRESET (no reset pin and no
`no_swreset`), PIXFMT (0x3A), MADCTL (0x36, unless the model turns it off), INVON or INVOFF, brightness, SLPOUT
(unless `no_slpout`) and DISPON, with their delays.

## Models and dimensions

- A generic chip model uses the controller's native size; a specific panel gets its own `extend()`ed model.
  Cutting a chip model down to one panel breaks offsets and rotation for every other panel
  ([example](https://github.com/esphome/esphome/pull/22525#pullrequestreview-6111539189)).
- Define the chip instance first, named after the controller, then extend it per board. Width, height and similar
  values are model defaults, not custom constructor arguments or C++; init bytes that encode the resolution are
  computed from the configured size, so users can still override it.
- Board models are named as printed on the board, with no filler suffixes (`-base`) and no second name for the
  same screen. Existing model names are not renamed: that breaks user configs.
- A board model pre-configures the board's fixed pins and needs (`reset_pin`, `cs_pin`, expander pins,
  `requires={"psram"}`), so the user only writes `model:`. An expander pin already implies the expander.
- Before accepting a new chip model or driver class, check whether an existing model already drives the chip;
  vendor demo timings do not prove a new driver is needed.

## Init sequences

- A model's init sequence repeats none of the commands the driver adds (above) or their delays, and uses no
  `no_slpout=True` just to keep a vendor delay. CASET/RASET stay out of it too: the driver sends them before every
  pixel write.
- Strip redundant vendor commands (a page select already active, TEON on a board that does not use it, repeated
  power-on defaults), keeping the final page-0 select, and retest on the panel after each removal.
- Question delays copied from vendor code: use the model's `reset_delay`, not a `delay(120)` at the start; the
  driver already times reset to SLPOUT.
- Init sequences and their delays are built in Python, never as tables or runtime detection in C++. Shared
  sequence code belongs in `mipi`, not `display`. Delays in config keep their time unit.
- Panel-specific settings stay out of the generic chip model: leave its sequence empty if it is all panel
  specific, and comment register bits that pick a panel-dependent mode.

## Transforms, rotation and orientation

- A model's `transforms` must match what the controller can do: a chip that cannot swap axes must not claim
  hardware 90/270. Rotation is tested at 0, 90, 180 and 270. Do not restate the parent's `transforms`.
- The default orientation is the native, unrotated one for displays and touchscreens; users rotate with
  `transform`/`rotation`. A touch driver that takes its raw maximums from the display uses the native, unswapped
  width and height.
- Drivers publish display metadata and set `has_hardware_rotation` when they rotate themselves, so LVGL skips
  software rotation and its extra buffer.
- Offsets use the mipi `dimensions` options (`offset_height`), not new keys, and only for models that support
  them.

## Config schema

- Model-specific options and validation go through the model class hooks (on the `epaper_spi` model base:
  `get_config_options()`, `validate_config()`, a model `to_code`), not branches in the shared `display.py`.
- A value the init sequence fixes is a model default, not a user option. Needed pins are `Required`, and use
  the standard keys (`reset_pin`, `enable_pin`), not custom ones.
- Board power rails use a `power_supply` with `enable_on_boot: true`, not `on_boot` lambdas or `gpio_config`
  calls in the driver.

## Driver structure

- Never block the loop: no `delay()`, busy-waits or `App.feed_wdt()` in `draw_pixel_at`; split transfers across
  `loop()` calls and use the existing state machine instead of overriding `loop()`.
- Reuse the base class (`draw_pixel_at`, `fill`, `reset`, command and data helpers, `transfer_data`) and move code
  two drivers share into a common base. Colour conversion lives in `colorconv.h` or `display_color_utils.h`.
- Select CS once per write sequence, not per chunk or row.
- Failures after `setup()` set a warning; an e-paper busy timeout also powers the panel off. `on_shutdown()`
  turns panel outputs and power rails off.
- Clip drawing that overhangs the screen edge.

## Memory and performance

- Optional features cost nothing unless configured: emit the define only when used, include its headers and
  gate whole functions under it, and watch struct padding.
- Do not add a cost to every display user for one driver, such as making drawing primitives virtual. Prefer the
  driver's bulk `draw_pixels_at` over per-pixel loops, and avoid per-byte `SplitBuffer::operator[]` in hot loops.
- A new decoder or library comes with measured code size, not only the automated memory report.
- A changed colour mapping on an existing panel is a breaking change and needs colour conversion tests. On
  e-paper, white is white and black is black.

## Testing, docs and process

- Do not ask for per-model YAML compile tests for mipi_spi, mipi_dsi or mipi_rgb models; the Python unit tests
  already check every model. Real behaviour changes still need tests.
- Every init or timing change, including one made in review, is retested on the real panel, and the docs PR is
  linked before merge.
- New e-paper models go in `epaper_spi`, never `waveshare_epaper`.
- No force pushes once review has started; merge `dev` instead.

## LVGL and touchscreens

- LVGL config is user-friendly rather than a copy of the C API: floats where the user thinks in fractions,
  semantic types, no placeholder parts. LVGL defines go through `LV_DEFINES` so build flags can override them.
- Fix problems at the right layer: update coalescing belongs in LVGL or a script waiting for idle, not a display
  driver queue.
- Touchscreens: `interrupt_pin` is optional and polling is the fallback; an expander pin is attached as an
  interrupt only when `is_internal()`. A release is signalled by not reporting the touch again, pressure-0 points
  are ignored, per-read logs are `LOGV`, and a successful read clears the warning.

## Where display review differs from the generic rules

- No new test YAML per display model, unlike the usual "test every platform" rule.
- Init sequences are cut to the minimum even where vendor code sends more; the driver's automatic commands win.
- Native size over panel size for generic chip models.
- A test on the real panel after every init or timing change.
- Code reuse and moving shared code into a base class weigh more than in other components.

## Do not

- Rename existing models or add a second model name for the same screen.
- Link the ESP-IDF vendor component in a model; ESPHome does not use it.
- Remove `final` or add production code only to make testing easier.
- Mask broken bit packing with extra masks; fix the packing.
- Chase bot nitpicks, or grow the PR's scope late; new ideas go in a follow-up PR.

# nrf_rescue: no-touch recovery for risky nRF52 flashes

Test-only ESPHome external component for nRF52840 boards with the Adafruit UF2 bootloader (ItsyBitsy,
bootloader 0.9.0 with S140 6.1.1 when tested; the build fails on any other chip or bootloader). Add it to a test build that might lose its USB port. Whatever goes
wrong, the board ends up in the bootloader's serial DFU mode (`239a:0051`, same USB serial number as the app),
where `tools/flash.sh` can flash it again without a person. Never ship it in a restored build.

## What it does

- `deadline` (default 90 s, 0 = off): an RTC2 tick interrupt, independent of the main loop and the kernel timer,
  resets the board into the bootloader when the time is up. Works even when the app is alive but USB is dead.
- Watchdog or CPU lockup reset: checked from `RESETREAS` at the Zephyr `EARLY` init level, before anything else.
  ESPHome's watchdog is 30 s on Adafruit bootloader boards. The hook clears `RESETREAS` (or a stale DOG bit would
  send every later boot to DFU), so ESPHome's own reset reason reads empty in these builds.
- Fatal error: needs `logger-hook.patch` (one weak hook call at the top of the logger's
  `k_sys_fatal_error_handler`). It records the reason, PC/LR/xPSR, r0-r3/r12, CFSR/HFSR, PSP/MSP and the thread.
  The logger's own `crash_buf` is a local symbol and cannot be read from outside.
- `max_boots` (default 5): that many resets in a row of the same image (config hash) without a power cycle enter the
  bootloader. Covers a crash loop in a tree without the hook (each crash reboots through `arch_restart`).
- Bootloader entry is GPREGRET `0x57` (DFU_MAGIC_UF2_RESET, Adafruit_nRF52_Bootloader src/main.c; `0x4e` is serial
  only). With USB mounted the bootloader cancels its 3 s timeout and waits, feeding the watchdog.

Not covered: a hang before `POST_KERNEL` init, where RTC2 starts, on a cold start with no watchdog running yet. Keep a
physical way to reach the bootloader when testing early init code.

Evidence: the failing boot keeps a `.noinit` record (fault, events, stack high-water marks of up to 10 threads and the
ISR stack sampled at 8 Hz and at the fault, the last 768 bytes of log output). It asks for a plain reset, the same
image boots once more, copies the record to flash page `0xF1000` at `EARLY` init (direct NVMC writes) and then enters
the bootloader. Any later image with this component prints the record every `report_every` (15 s), one line per
50 ms so the 1 KB CDC ring never drops. The page sits inside the app partition but above any image used so far
(the Adafruit single-bank DFU only erases the pages the new image needs), below `settings_storage` (0xF2000).

`.noinit` must stay below 0x20007F7C: the bootloader's RAM starts at 0x20008000 and its double-reset word is at
0x20007F7C. Check `nm -S zephyr.elf | grep nrf_rescue_ram` (0x20003f08 on these builds).

## Options

```yaml
nrf_rescue:
  deadline: 120s       # 0s: off
  max_boots: 5         # 0: off
  flash_page: 0xF1000  # the reader must use the same page; READER_ZIP picks a reader built with another
  stack_info: true     # CONFIG_INIT_STACKS and the 8 Hz stack high-water sampling
  keep_record: false   # true (the reader): the deadline enters the bootloader without saving a record
  assert: false        # CONFIG_ASSERT
  log_tail: true       # registers a log callback (USE_LOG_LISTENERS)
  report_every: 15s
  self_test: none      # fault | hang: 10 s after boot, to prove the fatal and watchdog paths
  prj_conf:            # extra Kconfig for experiments
    USB_NRFX_WORK_QUEUE_STACK_SIZE: 2048
```

Events: other code can call `extern "C" void nrf_rescue_event(uint16_t code, uint32_t arg)` (define it weak in
that file so builds without the component link). Each event stores time, thread, ISR flag and `sp_free`, the bytes
left between the stack pointer and the thread's stack start. Codes 5 and up from the main thread are dropped, so use
them for per-log-line probes where only other threads and ISRs matter. The USB CDC investigation in
`reference/recipes/nrf52.md` used 1 rate callback, 2 DTR change, 3 console write from another thread, 4 rate posted
to the scheduler, 5 debug scheduler timer log, 6 log from another thread, 7 emergency console path.

## Flow

1. `esphome compile reader.yaml`. Back up the board first: 1200 baud touch, then
   `cp /Volumes/ITSY840BOOT/CURRENT.UF2 backup.uf2` (reading the volume works even where writing it is blocked),
   `tools/uf2tohex.py backup.uf2 app.hex` (0x26000 up to the last non-FF byte) and
   `python -m nordicsemi.__main__ dfu genpkg --dev-type 0x0052 --sd-req 0x00B6 --application app.hex app.zip`.
   The backup addresses, `--sd-req` and the bundled reader are for S140 v6. A board with S140 v7 (XIAO) has its app
   at 0x27000 (`uf2tohex.py backup.uf2 app.hex 0x27000`) and needs its own `--sd-req`, and the reader's `board` and
   `bootloader` changed to match.
2. Prove the rescue on the reader at least twice: `tools/flash.sh <reader firmware.zip>`, then
   `tools/cap.py 100 out.txt --until-boot` must end in `mode boot` at about 60 s, and the next flash must work.
   Prove the fault and hang paths once with `self_test: fault` and `self_test: hang` (watchdog, about 40 s).
3. Only then flash the risky build: `tools/run1.sh NAME` (run from the config dir) flashes it, captures until it
   drops into the bootloader, flashes the reader and prints the record.
4. Restore the board's usual image with `tools/flash.sh app.zip` and check it logs.

`tools/flash.sh` finds the board by its USB serial number (`NRF_SER`; the bootloader keeps the app's) and tells the
bootloader by its VID (`NRF_BOOT_VID`, default `239A`), touches the
app at 1200 baud if it runs, and runs adafruit-nrfutil serial DFU (`--singlebank`) on the bootloader port, with three
tries; it never needed a retry in about 25 runs. The tools run under `NRF_PY` (default `python3`), which needs
pyserial, intelhex and adafruit-nrfutil; ESPHome's sdk-nrf Python environment has them. `tools/cap.py SECS OUT [--until-boot]
[--noopen-until S]` logs the port with timestamps and mode changes (app, boot, absent) and reopens it as needed.

## Reading a record

- `seq` goes up by one per saved record and `hash` is the failed build's config hash; a `seq` that did not change
  since the last read means the record is from an earlier run, not this one.
- `why`: deadline, fatal, watchdog, lockup, max_boots. `rr` is RESETREAS of the boot that saved it (0x4 SREQ,
  0x2 DOG). `up` and `ticks` (8 Hz) tell how long the failed boot ran.
- Fatal `reason` 16 and up are the ARM reasons in `zephyr/arch/arm/arch.h` (25 precise bus, 26 imprecise bus,
  32 usage stack overflow, 35 illegal EPSR: a jump to an even address, usually a corrupted return address).
- A stack whose `unused_min` stays about 127 B while it really needs more is a sign of an overflow that skipped its
  bottom bytes (see `reference/recipes/nrf52.md`, debug_scheduler USB CDC port): neither the MPU guard nor `CONFIG_STACK_SENTINEL` fires then.
  Rebuild with the suspect stack doubled through `prj_conf` and read its real high-water mark.

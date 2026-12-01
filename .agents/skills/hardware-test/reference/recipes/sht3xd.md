# SHT3x (sht3xd)

## Recovery on a fake bus ([#23298](https://github.com/esphome/esphome/pull/23298))

`scripts/i2c_sim/sht3x/shtfake.hpp` is an in-firmware `I2CBus` with two fake SHT3x chips (0x44 with
`heater_enabled: false`, 0x45 with `heater_enabled: true`), swapped in from an `on_boot` priority 700 lambda.
`sht-common.yaml` builds it for an ESP32-S3 (USB_SERIAL_JTAG logger, no Wi-Fi, a real `i2c:` block only for codegen);
`example.yaml` is the per-run file. The fake models:

- the busy window after a soft reset (`reset_us`), answered with a NACK or with an ACK whose command is dropped
  (`drop_mode`);
- the heater: a measurement with the heater on reads 27.5 C and 40 %, with it off 22.5 C and 45 %, so a publish taken
  with the heater wrongly off shows in the value;
- the 15 ms single shot conversion, serial number and status reads with CRC, and 100 kHz wire time;
- disconnects (every transaction NACKed; a reconnect after a NACKed transaction counts as a power cycle, an outage
  that no transaction saw keeps the chip state) and a NACK on the heater enable command.

It logs the time from the end of each reset to the next command. `tick()` runs a scripted timeline (normal, a disconnect
with NACK, one with dropped commands, the heater fault, a busy window sweep of 1000, 1900, 2500 and 4000 us; build with
`-DSHTFAKE_RESET_US=<us>` to pin one window for every phase) and then a 600 s soak driven by a fixed seed PRNG, so the
PR and dev see the same episodes. Grep the `PHASE` and `SOAK` lines. One run takes about 13 minutes; capture 800 s with
`serial_capture.py --reset`.

On a real SHT3x the chip stays busy for about 0.29 ms after a soft reset taken with the heater off and after a heater
enable command (not after a heater disable, and not after a reset taken with the heater on). At 100 kHz the 2 byte
command write (about 0.41 ms) hides this; at 400 kHz (about 0.1 ms) a command sent right after is NACKed every time.
Time the reset-to-command gaps in a pass-through `I2CBus` and log them later from an `interval:`, because logging
inline adds about 250 us and hides the problem. A soft reset clears the heater but did not set status bit 4.

# Generic SPI register chip recorder (#23539, #23537)

`spirec.hpp`: fake SPI chips (256 byte register file, auto-increment, a per-chip decoder for the header) and a recorder
of every chip select window. Protocols: `P_ADDR` (one address byte; decoders `dec_read_bit7` for Bosch, ST and TDK,
`dec_write_bit7` for Maxim and Semtech, `dec_ens160`, `dec_ina` (4 bytes per register), `dec_as3935`, `dec_rc522`,
`dec_cc1101` (status registers at 0x80 and up)), `P_MCP23S` (opcode and register), `P_MCP2515` (READ, WRITE, BITMOD,
READ STATUS, RX buffer, LOAD TX, RESET), `P_ST25R` (0xFB space-B prefix, FIFO, direct commands), `P_ADE` (16-bit
register and R/W byte). Per-chip `setup_*()` and `*_hook()` give IDs and status bits so setup passes (bme280, bmp280,
bmp3xx, bmp581, ens160, spa06, lis2dw12, icm20689, ina228, max31856, max31865, mcp2515 (plus `mcp2515_rx()` for a
frame), mcp23s08/17, rc522, as3935, ade7953, cc1101, st25r, sx127x (plus `sx127x_rx()` and a fake `DioPin` for DIO0)).

Modes:
- Software bus: `install_bus_sw(bus)` and `attach_sw(dev, idx)` at on_boot 1100 (fake CLK, MOSI, MISO and CS).
- `-DSPIREC_HW`: `attach_hw(bus, dev, idx, rate[, bit order])` at on_boot 999 puts a tee delegate in front of the
  real hardware delegate (call kinds recorded as K: t byte, pN in-place, xN tx/rx, wN write_array, rN read_array).
  On ESP-IDF it also runs SPI3 as a slave sniffer on the same pads (GPIO matrix, no wiring), with CS rerouted per
  device, so each window's wire bytes are recorded (W, up to 64 bytes; mode and LSB first follow the device).
  `chip.passthru = true` keeps a real chip's replies, for a tee in front of a real chip.
- ESP-IDF allows only 6 devices per SPI host, so a hardware bus run takes the drivers in groups of five.
- `dump(phase, last)` prints `REC CASE/T/K/W/REGS/END` and sensor states (`REC S name bits`). Identical consecutive
  windows are folded at record time (`xN`); an ESP8266 keeps 120 distinct windows per chip, other platforms 600.
  Pass `last = true` on the final dump or the log keeps growing until the heap runs out.

Run each config once per build with a bounded `serial_capture.py --reset` capture and compare the `REC` lines of the
two logs chip by chip and phase by phase; mask the MOSI bytes of `read_array` calls (K `rN`) before comparing, since
they are whatever the delegate's buffer holds.

ESP-IDF fact: `read_array` (no tx buffer) clocks stale buffer bytes out on MOSI, not zeros; a per-byte `transfer(0)`
sends zeros.

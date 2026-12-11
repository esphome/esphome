# crc16 and crc16be helpers on the ESP8266, checked through modbus (esphome#23519)

`scripts/crc16/` A/Bs `esphome::crc16()` and `crc16be()` on an ESP8266 devkit with no extra wiring: `common.yaml` runs
`modbus_controller` on UART0, which is the board's own USB serial bridge, with the host as the modbus server, so logs
go over the API (`logger: baud_rate: 0`). Copy `example.yaml` to `NAME.yaml` per build.

- `crc16test.hpp` prints every 45 s `CRCV <input> <19 values>` (reflected polys a001 and 8408 with several inits and
  refin/refout, crc16be 0x1021 variants, and crc16be 0x8005 as a bitwise-path control), `CRCC` chained results (two
  calls must equal one pass) and `CRCT` cycle counts over 4 KB.
- `crc16ref.py` prints the expected lines from a bitwise model cross-checked against `crcmod` (`pip install crcmod`;
  crcmod XORs the initial value with xorOut first) and catalogue check values; `crc16ref.py LOG...` counts matches.
- `mbsim.py PORT SECS OUT.jsonl` is the modbus server on the USB serial (DTR/RTS low): it checks every request CRC,
  answers with unique register values, flips a CRC byte in every 6th response and a data byte in every 13th, which
  the device must drop. `mbcheck.py NAME` matches the published values (`mbt` log lines; a U_DWORD arrives as float32)
  to the responses sent while the API log was attached and counts `parse failed`.
- `run.sh NAME PORT` (env `TREE`, `SECS`) runs the simulator and a bounded `esphome logs` over the API together.
- `disload.py ELF...` lists the load instructions inside `crc16`/`crc16be` (env `XTENSA_PREFIX`, default
  `xtensa-lx106-elf-` on PATH).

Facts:

- GCC narrows `uint32_table[i] >> 16` to an `l16ui`; on a PROGMEM table that raises Exception (3) LoadStoreError on the
  ESP8266 (no emulation), a crash loop about every 2 s. When the build crash-loops the logs never reach the API:
  capture UART0 at 9600 with `serial_capture.py --baud 9600 --reset`.
- Flash-resident 32-bit table reads cost about 1.6x DRAM reads per CRC byte. On Arduino core 3.1.2 `pgm_read_word()`
  is an out-of-line call to `pgm_read_dword_unaligned`, so a per-byte PROGMEM `uint16_t` table read costs about 84
  cycles per byte against 19 from DRAM (4.4x). `volatile` table reads emit a `memw` before each `l32i.n`.
- Inside an `esphome: includes:` header call plain `yield()`: `main.cpp` defines `yield()` as `esphome::yield()`, so
  `esphome::yield()` there fails to compile on the ESP8266.
- Do not name arrays `B1`, `B4` and so on in a test header: Arduino's `binary.h` defines them as macros.

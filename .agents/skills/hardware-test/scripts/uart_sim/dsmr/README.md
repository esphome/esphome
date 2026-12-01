# DSMR / P1 meter simulator (#23459)

The host is the meter, with no wiring: on a devkit with a USB serial bridge (an ESP32-PICO-D4 or a NodeMCU) the
bridge drives UART0 RX (GPIO3) and reads UART0 TX (GPIO1). The test configs put `dsmr` on RX GPIO3 and write the
`telegram` value (P1 out) to GPIO1, with `logger: baud_rate: 0` and the logs over the API. ESP32 uses a second UART
for P1 out; ESP8266 shares hardware UART0.

- `dsmrsim.py`: telegram builders, CRC16, malformed variants and Smarty AES-GCM frames (see its docstring); it also
  runs as a standalone meter.
- `gen.py OUTDIR`: configs `dm<32|66><a|b|c><p|d>` (a = DSMR 5 with CRC, b = 9600 7E1 with request pin, c = encrypted).
- `drive.py NAME PORT KIND OUT.json [--soak S] [--host ADDRESS]`: opens the port with DTR/RTS low plus an RTS reset
  pulse (a plain open can leave an ESP8266 devkit in download mode), connects the API, runs the cases and writes the
  JSON, the logs and the P1 out bytes. The `telegram` text sensor is internal by default (no API state), so the
  checks use the on_value `TG len=` log line and the P1 out bytes, which are the published value byte for byte.
- Known behaviour (dev and dsmr_parser 1.12.0): after a telegram is parsed the component flushes the UART RX buffer,
  so of two telegrams that arrive back to back only the first is published.

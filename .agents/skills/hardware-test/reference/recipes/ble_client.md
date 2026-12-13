# ble_client

## Write and notify by handle, peripheral restart and drop (#23901, #23903)

`scripts/ble_write_notify/`: an ESP32-C3 `esp32_ble_server` peripheral (`peripheral.yaml`) and a classic ESP32
`ble_client` central (`central-common.yaml`), both on Wi-Fi with a plaintext API. The peripheral's `gattslog`
component logs every GATT write the server receives (`SRV WRITE handle= type=RSP|NO_RSP len= data=`) and its `P Drop`
button disconnects the central from the peripheral side; a 128-bit service has a characteristic with every property
(notified every 3 s), a write-only and a write-without-response one, and a 0xFFE0/0xFFE1 service answers Anova
commands (any other write gets an `H` marker notification). The central's `notelog` component logs `SEARCH_CMPL`,
`REG_FOR_NOTIFY`, `NOTIFY` and `WRITE_CHAR_EVT` by handle. Central entities: `ble_client.ble_write` buttons to the
response, no-response and a missing characteristic, `ble_client` binary outputs (switches) to the same three, and a
notify sensor.

Run files: `central-plain.yaml` (works on any tree), `central-helper.yaml` (adds `H Run`, a lambda that calls
`find_char_handle()` with 128-bit, 16-bit and missing UUIDs and `write_char()` with both write types and handle 0;
needs #23901) and `central-anova.yaml` (the `anova` climate, one of the components #23903 moved to the helpers).
`run.sh LABEL plain|helper|anova` uploads the central (`PERI_BT_MAC` goes in as `-s peri_mac`), captures both serial
ports, runs `drive.py` (three rounds of every button and switch: connected, after `P Restart`, after `P Drop`) and
`ana.py LABEL`, which counts per build the client errors (`Characteristic not found`, writes to handle 0x0000, not
connected), triggers, notify registrations, notifications and write results by handle, helper lines and the
peripheral's writes by handle, type and bytes; it exits 1 on a crash line from either board, when the peripheral saw
no characteristic write (notify subscription writes to the CCCD do not count), when it saw the `C1` byte that only
`W Missing` sends, or when the central logged fewer than three `SEARCH_CMPL` (the connect and the two reconnects, so
an empty capture or a missed reconnect fails). Compare a PR build with its base build: the peripheral write lists and
handles must match, and the missing characteristic must log one error per press and write nothing.

- The C3's Bluetooth address is its base MAC + 2.
- A write sent right after `register_for_notify` reaches the server before the CCCD write, so the server's reply
  notification to that first write is lost. That is the test order, not a bug: give the link time to settle first
  (`drive.py` waits 20 s).
- Boards with an FTDI bridge such as the M5Stack Atom Lite only flash at 115200; `run.sh` runs `esphome upload` itself
  because `--upload_speed` is an option of the upload command. esptool 5 wants `--after` before the command
  (`esptool --port <port> --after no-reset write-flash ...`).

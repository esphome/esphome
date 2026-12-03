# Improv serial and BLE (#22597)

`scripts/improv/` drives Improv on a freshly erased board with no saved network:

- `improvcli.py PORT OUT --secrets FILE`: Improv serial client. It shares the console with the logs and parses
  frames out of the log stream. The flow: 300 stray bytes with no `I` in them, state, info, network state, scan, a
  bad password (expect `unable_to_connect` after about 30 s), the real password, then state and network state
  again. It ends with a count of frames, bad frames, port resets, reboots and log lines. Credentials come from the
  secrets file and are never printed, and the SSID is masked in scan results. It reopens a native USB port that
  re-enumerates. A reboot is counted from each new `Running through setup()` log line after the settle, so a board
  behind a USB-UART bridge that reboots without a port reset is caught too.
  Every request must get its reply; a missing reply, an unexpected error, a malformed frame, a port reset or a
  reboot fails the run. `--skip-bad` leaves out the bad password case, `--keep-dtr` leaves DTR asserted,
  `--allow-reset` accepts a reboot.
- `improvble.py NAME SECRETS`: Improv BLE client (bleak). Finds the device by name, sends WIFI_SETTINGS and prints
  the state changes and the RPC result URLs. Needs `improv_ble` (formerly `esp32_improv`) with `authorizer: none`
  and a `next_url`; the result must carry a URL.
- `common.yaml`: package with Wi-Fi and no network, `web_server`, `improv_serial` with a `next_url` (so the
  provisioned reply carries URLs) and an ALIVE line every 5 s. `example-esp32.yaml` uses it on a classic ESP32.
- `run.sh NAME [improvcli args]` (env `TREE`, `PORT`, `SECRETS`, `PY`): compile, erase, flash and run the client.
  It erases with esptool, so ESP chips only; on LibreTiny or RP2040 erase and flash with that platform's tools and
  run `improvcli.py` directly. Both clients end with PASS or FAIL and exit non-zero on FAIL.

Per board:

- Improv serial uses the logger's UART, so the client must open the port the log is on. On LibreTiny check which
  UART `logger: hardware_uart: DEFAULT` resolves to (see the board notes).
- BW15: drop `web_server:` or add an `ap:` (it resets during setup otherwise), and pass `--allow-reset` for the known
  reboot after `Disabling AP`; the provisioned reply usually goes out first, not always. See `reference/boards.md`.
- ESP32-C3 on USB_SERIAL_JTAG: passes with and without `--keep-dtr`; its reboots only show in the
  `Running through setup()` count (see `reference/boards.md`). The scan returns only the last scan's results, which
  are empty in the first seconds after boot; use `--settle 10` or more when the target network should be listed.
- Pico 2 W: run with `--keep-dtr` (see `reference/boards.md`). Its Improv scan lists no networks, on dev and PR alike.
- Erase the flash between builds: a saved network skips the provisioning path entirely. Both clients fail at once
  when the board already reports `provisioned`; erase the flash first. A new config name does not help: the
  network is saved under a fixed key when the config has no `networks:`. A provisioned board also stops advertising
  Improv over BLE, so `improvble.py` reports the device as not found.
- If the real password fails right after the bad password case, rerun once before blaming the change: on the C3 it
  failed once (`Auth Leave` while Wi-Fi was still retrying the bad network) and passed on every rerun.

When posting results:

- Scan results list the neighbours' SSIDs; filter `RPC cmd=4 len=[1-9]` lines out of anything you post.
- Mask IP addresses in the result URLs.
- Cover a long password too: provision once against a network whose password is 20 characters or more (the client
  prints the length).

## Improv serial scan reply over the logger UART (#22758)

- `scripts/improv/improvscan.py PORT OUT [--settle S]` (on `improvcli.py`'s frame parser) sends an Improv RPC request
  scan (command 0x04) and records each reply frame (checksum, strings, auth field bytes and length) until the
  end-of-list reply. Opening the port resets a D1 mini and a classic ESP32 (see `reference/boards.md`), so it waits
  30 s before sending.
- A connected device frees its scan list, so the reply is just the end-of-list frame. Add a `wifi_info:`
  `scan_results:` text sensor to keep the list.
- For an auth `NO` entry you need an open network in range: run an AP-only build without a password on a second board
  (`scripts/improv/openap32.yaml`).
- Scan replies list the neighbours' SSIDs; filter them out of anything you post.

## USB Serial/JTAG RX ring heap check (#23171)

`scripts/improv/usj-heap-common.yaml` (with `usj-heap-c3.yaml` and `usj-heap-s3.yaml`) logs the free internal heap
and largest block from an `on_boot` priority 800 lambda and every 10 s, plus a 20 lines/s `SEQ` burst, with
`logger: hardware_uart: USB_SERIAL_JTAG` and no `improv_serial`. Reset from the host and capture each boot for about
36 s; compare the boot values of five boots per build.

- The `on_boot` priority 800 value is the same to the byte on every boot of one image (a second value 132 B lower
  shows up now and then on every build), far cleaner than a reading 30 s in. A 512 B to 65 B ring saved 444 B on the
  S3 (ESP-IDF rounds 65 up to 68) but 312 B on the C3, both the same on every boot.
- `usjstress.py PORT OUT SECONDS` writes text lines and random bytes into the console while capturing it; host
  writes into a console nobody reads (about 41 KB) never timed out. `burstchk.py RAW...` then checks every `SEQ`
  number per boot for gaps, duplicates and broken lines; it also serves the log burst check in the logger console
  stack section below.
- Opening a C3 or S3 USB Serial/JTAG port with DTR and RTS low resets the chip once (`rst:0x15
  USB_UART_CHIP_RESET`); start host writes 10 s after opening.

## Logger console stack (#22596, #22597)

- Log burst during Improv: an interval that logs 10 numbered `SEQ <n>` lines plus 10 lines without arguments per
  second. Check the raw capture for gaps, duplicates and broken lines, ignoring a partial first or last line.
- Console echo without Improv: `esphome: platformio_options: build_flags: [-DUSE_LOGGER_CONSOLE]` plus a 20 ms
  interval calling `logger::global_logger->console_read()` and `console_write()`. Host writes of up to 300 bytes echo
  exactly on ESP32 UART0 (ESP-IDF and Arduino), ESP8266 UART0, C3 and S3 USB_SERIAL_JTAG and RP2040 USB_CDC. Only
  the S3 USB_CDC (OTG) console keeps just the first 91 bytes of one larger write (the ESP-IDF RX buffer).
- ESP32-S3 `hardware_uart: USB_CDC` with `improv_serial` is refused by config validation; use USB_SERIAL_JTAG.
- ESP32-C3 `hardware_uart: USB_CDC` with Improv: the device never reads its USB Serial/JTAG port, so a host
  `flush()` (tcdrain) blocks forever. Send requests without a flush and with a `write_timeout`.
- A right password that fails right after the wrong password case is a Wi-Fi retry race (the connect fails at once
  after the new settings and RETRY_HIDDEN does not resolve within 30 s); rerun before blaming the change. For a clean
  start on every run, reflash and call `global_preferences->reset()` from an `on_boot` priority 800 lambda.
- The device logs the Improv password at DEBUG; keep raw captures local.

## Log macro rewrites, A/B by log text (#22758)

`scripts/log_macros/`: `lm-common.yaml` (one entity of every common platform plus `improv_serial` and `web_server`),
`drive.py HOST OUT` (presses the exercise button, reads API sensor states and web_server JSON) and `norm.py SERIAL`
(keeps config dump lines, `lm` lines and state lines, and replaces addresses, the device name, signal, setup times
and per-boot values with placeholders instead of dropping the lines) so two builds' captures diff cleanly. Recent ESPHome logs sensor states and switch, light and fan calls only at VERBOSE; at
DEBUG a log diff sees none of them, so `lm-common.yaml` logs at VERBOSE.

## Max-size Improv frame into a small console ring (#23364)

- `scripts/improv_max/improvmax.py PORT OUT --secrets FILE [--reset] [--sync-burst]` (uses `../improv/improvcli.py`)
  runs one boot per round: state, GET_DEVICE_INFO, GET_WIFI_NETWORKS, a 109-byte WIFI_SETTINGS frame (32-character
  SSID and 63-character passphrase for a network that does not exist: expect `unable_to_connect` after 30 s and
  `Received settings: SSID=<that SSID>,` echoed intact in the log), then the real network (expect an RPC result URL).
  `--sync-burst` sends the max frame right after a `BURSTSTART` line, while the device is blocked writing 40 dense log
  lines. Credentials are never printed.
- `run.sh max NAME YAML PORT ROUNDS` (env `TREE`, `SECRETS`) uploads `esp8266.yaml` or `c3.yaml` and loops rounds,
  erasing the saved network between rounds with esptool `erase-region` (ESP8266 4 MB preferences sector
  `0x3FB000 0x1000`; ESP32-C3 default IDF table nvs `0x390000 0x70000`; override with `ERASE_REGION`). `densechk.py`
  checks SEQ gaps and that every dense burst arrived intact; a capture that starts mid-burst and a burst cut by a reset
  are skipped, not counted as broken.
- `heapfree.h` logs the real console RX ring size (`Serial.getRxBufferSize()` on the ESP8266) and RX overruns.
- A backup image whose app logs nowhere on USB Serial/JTAG prints only the ROM banner after a restore; compare it to an
  earlier backup (`cmp -l`: only NVS bytes differ) to show it is the same app.

## RP2 UART0 console A/B (#23364)

- `scripts/improv_max/runp.sh NAME ROUNDS` (env `TREE`, `CDC`, `UART`) uploads `rp2.yaml` (Pico 2 W, logger on UART0
  through a USB serial adapter) over USB CDC, then per round reboots with the 1200 baud touch and `picotool reboot`
  and runs `improvmax.py` on the adapter. `rp2.yaml` wipes the preferences on every boot so each round starts
  unprovisioned; `heapfree.h` logs the queue size and `Serial1.overflow()` as `RX OVERRUN`.
- Result: dev's 32 B arduino-pico queue lost the 109 B frame 6 of 6 times (and the 34 B real network frame 5 of 6);
  the PR's 128 B queue passed 12 of 12.
- Before #23408, improv_serial dropped a request whose first byte arrived within 100 ms of the previous frame. On such
  a build set `IMPROV_GAP=0.25` to make `improvcli.py`'s `ask()` pause before every request.

## Back-to-back frames (#23408)

- `scripts/improv_max/b2b.py PORT OUT ROUNDS` sends state, info, scan and state in one write and one by one right after
  each reply, bare and with `\n`, plus bad checksum + good and checksummed but unparseable + good pairs; it prints
  counts only. `run.sh b2b NAME YAML PORT ROUNDS` builds, uploads, erases the preferences, runs `b2b.py` and then two
  `improvmax.py` rounds.
- Dev before #23408: bare back-to-back frames lose exactly half (50 of 100 on the ESP8266 and the C3); with `\n` all
  are answered.

## esp-web-tools dialog in a real browser (esp-web-tools #787, #788, #789)

`scripts/esp_web_tools/` (README) runs an installed Chrome through puppeteer-core with an isolated profile and
`navigator.serial` replaced by a fake that talks to the board through `serial_ws_bridge.py`. The whole dialog runs for
real: dashboard, Improv provisioning, erase and install through esptool-js (the USB Serial/JTAG reset works through the
fake), and Next.

- The bridge's `reset` needs a DTR edge before the RTS pulse on macOS; a lone RTS change does not reset a C3 or S3.
- A connected ESPHome device answers the scan with an empty list, so "Change Wi-Fi" shows "Join other"; pick it and type the name (the same for a hidden network).
- Change Wi-Fi with a wrong password on dev: the device tries every access point of a mesh network and reports
  `unable_to_connect` after 90 s; a fresh connect reports after 30 s. Network state (RPC 7) first shipped in ESPHome
  2026.9.0; 2026.8.2 is the "no network state" control (it needs its own ESP-IDF install, see the README).

## Wi-Fi failure timing and replaced attempts over Improv serial (#23698 to #23702)

`scripts/improv_wifi/wifidrv.py PORT OUT --secrets FILE` (uses `../improv/improvcli.py`) runs the whole flow in one
boot of an erased board: state, scan, a wrong password twice and a missing network twice on a fresh device, wrong
then right 1.0 s apart, then on the connected device a wrong password twice and a missing network twice (each
provisioned again when the failure leaves it offline), a replace 0.3 s and 2.5 s after the first send, and the same
credentials again. Each step prints a `RESULT` line: the outcome, the seconds to the Improv reply and, after a failure
on a connected device, the seconds until it logged `CONNSTATE 1` again (`before` if it was back before the reply,
`stayed` if it never went offline); a replace step adds `early=` with any reply to the first send that came before the
replace (on the ESP8266 baseline, `early=provisioned`). Each connected-device step first provisions the device again when its last
`CONNSTATE` is 0, and the run stops if that fails. The driver exits 1 (with `PROBLEM` lines) when a step got no reply,
a provisioning that must connect did not, a step whose last credentials were right (a replace, `conn-same`)
got `unable_to_connect` (so the ESP32 dev baseline below exits 1), an Improv error other than `unable_to_connect`
came back (`error-CODE`), an `--inject` round logged no `INJECT` line, or the board rebooted; it does not judge the
timing outcomes. `--sweep 1.5,2.0,2.5,3.0 --reps 3` runs
wrong-then-right rounds on a connected device; `--inject N` runs N correct provisions.

- `common.yaml` logs `CONNSTATE` on every `is_connected()` change; `example.yaml` is the per-run file.
  `run.sh NAME [args]` erases, flashes and runs it (output in `out/`, `OUTN` renames it).
- `summ.py NAME`: per step the connect attempts, attempts at another network than the one sent, `Auth Leave` and
  expected-leave lines, failures, saves. `ana.py NAME` flags a first attempt that failed within 0.5 s with no reason
  line and times `CONNSTATE 0`; `ana.py NAME --replace` looks at the replacing attempt instead, where reason lines of
the replaced attempt do not count. `ext.py RAW FROM TO
  [REGEX]` prints the log between two step markers with passwords masked.
- `inject.yaml` (test only, needs `WiFiComponent::get_connect_attempts()` from #23702) fails the first attempt of each
  provisioning by disconnecting the driver once `get_connect_attempts()` has been 1 for `WTEST_INJECT_MS` (300 ms). On
  ESP32 a round on a connected device fails with `reason='Unspecified'` and attempt 2 joins; on a fresh device the
  injected leave is taken as the expected leave of an earlier attempt. On ESP8266 `wifi_station_disconnect()` during an
  attempt raises no SDK event, so the attempt hangs until the component's own attempt timeout (about 46 s).
- What dev did before the fixes: retries after a failed Improv attempt joined the best held scan result (another
  network with the user's password, or the old network for a missing one); an ESP32 replace at 2.5 s logged
  `Auth Leave` and failed the new attempt; an ESP8266 on a connected device reported a wrong password or missing
  network as provisioned within 0.4 s and saved it, and its first attempt after leaving a connection failed 0.1 s in
  from the old disconnect event.
- Still on dev after the fixes: after an Improv failure on a connected device it never returns to its previous
  network, and the ESP8266 SDK keeps retrying the rejected credentials about every 5.5 s.
- On a connected RTL8720C (BW15) every new `WiFi.begin()` fails at once (`Connection failed; ret=-1`, reason 4), the
  scan right after returns no networks and the hidden-network retry joins; dev does the same.
- The provisioned reply logs the password at DEBUG and the Wi-Fi VERBOSE dump prints it: keep the `.raw` capture
  local (`.raw.ts` and `ext.py` mask it).

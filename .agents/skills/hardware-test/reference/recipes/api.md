# api

## Noise handshake and OTA encryption on the ESP8266 (#19062, #19233)

Host side timing is useless on a weak link; use an on-device bench with the minimum of five runs over
two boots. Provision a key with `noise_encryption_set_key` through aioesphomeapi and upload with
`espota2.run_ota(host, 8266, None, bin, noise_psk=key)` when the key is not in the yaml.

## Outgoing connection wake timing on a deep sleep build (#21077)

`templates/deep-sleep-outgoing-dut.yaml`: classic ESP32 ESP-IDF, `wifi: fast_connect`, `api: encryption` with a bare
`outgoing_connection:`, `deep_sleep` 15 s run and 15 s sleep, a `homeassistant` text sensor, and `millis()` logged
from `wifi: on_connect`, `api: on_client_connected` and the sensor's first `on_value`. Home Assistant's dial-in
listener is on 6054; reuse a device name it already has. Flash by USB, `serial_capture.py PORT 360 OUT --reset` for
12 cycles, then `scripts/api_outgoing/cycles.py OUT LABEL` prints per cycle the wifi, client and state millis with
the client-wifi and state-client gaps. Wi-Fi takes 4 to 8 s after a wake, so compare the client-wifi gap, and run
the PR twice around one base run because the spread is a few hundred ms.
Results: https://github.com/esphome/esphome/pull/21077#issuecomment-6254098014

## Outgoing connection on a mains build after a Wi-Fi drop (#21085)

`templates/outgoing-wifi-drop-dut.yaml`: classic ESP32, `outgoing_connection: delay: 2s`, a "Wifi cycle" button doing
`wifi.disable`, 4 s, `wifi.enable`, a `debug` loop-time sensor, millis from the wifi and api triggers. Flash by USB,
`serial_capture.py PORT SECONDS OUT --ms`, press the button N times 40 s apart with `api_button.py DEV_IP KEY press
"Wifi cycle"`, then `wificycles.py CAPTURE LABEL` prints per drop the Wi-Fi-to-dial gap, dials and dials closed, who
connected first, and the loop-time maxima. For the loop cost of polling, repeat with an unreachable
`host: 192.0.2.1`. Home Assistant refuses a dial-in while its own session is READY (`Refusing dial-in adoption`),
so after a drop every dial is closed and HA's incoming reconnect wins 11 to 33 s later; the measurable effect is the
first dial landing in the loop the network flag flips.
Results: https://github.com/esphome/esphome/pull/21085#issuecomment-6254742791

## User defined action listing and execution without a client library (#18882)

`scripts/api/rawactions.py HOST list` speaks the plaintext native API over a raw socket and decodes every
`ListEntitiesServicesResponse` by field number (argument fields 1 name, 2 type, 3 description, 4 example, 5 optional,
6 default_value), so new wire fields show up without waiting for the client library. `rawactions.py HOST exec ACTION
k=v ...` sends `ExecuteServiceRequest` with `sint32` ints (field 5, not the legacy int32 field 2), fixed32 floats,
length delimited strings and `int[]` as repeated sint32 (field 7); `ALLOW_MISSING=1` leaves arguments out on purpose
(the device then drops the call). `templates/api-actions-dut.yaml` (D1 mini, three actions, optional variables with
defaults) and `templates/api-actions-strings-dut.yaml` (required strings) log what arrived. String arguments are
`StringRef`s that are not null terminated: copy them with `snprintf("%.*s", size, c_str())` into a buffer before
logging, and do not pass `%.*s` to `logger.log`, whose validator counts it as one pattern.

## store_yaml recovery over the native API (#16445)

`scripts/api/syrecover.py HOST KEY OUTDIR [ORIGDIR]` (KEY `-` for plaintext) builds the client library's
`APINoiseFrameHelper` around a stub `APIConnection` subclass (the compiled helper type checks the connection, and
`ConnectionParams` needs every field), sends Hello, Authentication (never answered without a password) and
`DeviceCapabilitiesRequest`, then `GetYamlRequest` (161), collects `GetYamlResponse` (162) frames by field number
(1 data, 2 done, 3 total_size, 4 encoding) until done, requests again, decompresses with `compression.zstd` (Python 3.14, or the `zstandard` package) and
unpacks the envelope with the tree's `unpack_envelope` (run with `PYTHONPATH` on that tree). Configs in
`templates/store_yaml/`: entry files in `boards/`, a package one directory above them with `!secret` and an inline
OTA password,
so the redaction and the `..` paths are exercised. Repetitive YAML compresses into one chunk even at 22 KB; a 6 KB
include of random base64 lines with `include_secrets: true` gives four chunks (1390 byte packets). Rough edge at
0bd3738430: `include_secrets: true` fails the build when a package in another directory uses `!secret` and has no
`secrets.yaml` beside it; a copy next to the package works around it.
Results: https://github.com/esphome/esphome/pull/16445#issuecomment-6335435397

## Allocations of a connecting client (ratgdo/esphome-ratgdo#705)

An API client that connects allocates about 15 times on ESP32: the connection object, then the list entities and
initial state batches growing the `DeferredBatch` vector. A log subscription adds more per line. Connect before a
heap measurement and subscribe to logs only afterwards (`heap_alloc.md`).

## Native API connect/disconnect stress (#14679, #14687, #14706)

`scripts/api/connstress.py HOST [ITERATIONS] [CONCURRENCY]` (aioesphomeapi; `API_KEY` env for a noise key) opens and
closes native API connections as fast as it can, 500 attempts with 4 at a time by default, and ends with
`RESULT PASS` or `RESULT FAIL`. It is the test that found the raw lwIP socket heap corruption, so run it for any change to
the socket layer, the scheduler or locking on RP2040/RP2350 and ESP8266, with a bounded serial capture on the device:
the client only sees resets, the crash is in the log.

- RP2040/RP2350 before #14687: crashed after 3 or 4 iterations (`malloc` from the lwIP accept IRQ while the main loop
  was in `malloc`: double free in `~APIFrameHelper`, `_malloc_r` in `APIConnection()`); after: 500/500. #14679 first
  added the lwIP locking between the lwIP callbacks and the main loop on RP2040.
- ESP8266 before #14706: crashed within about 50 iterations (`umm_malloc_core` LoadStoreError, use after free of a
  closed PCB's callbacks); after: 490/500, the 10 failures are connection resets from overload, which is expected there.
- ESP32 (BSD sockets) passes 500/500 on both and is the control.
- Compare against dev on the same board; count reboots and decode crash addresses as well as the client's failures.

## API overflow buffer driven and counted on the device (#22771)

`scripts/api/overflow/`: `ovfwrap.hpp` wraps `APIOverflowBuffer::enqueue_iov` and `try_drain` with `-Wl,--wrap` and
counts calls and bytes; the `try_drain` symbol differs per platform (`...6socket11LWIPRawImplE` on ESP8266,
`...6socket13BSDSocketImplE` on ESP32 IDF), so pass it as a substitution and check `nm` shows both `__wrap_` symbols
(a wrong name silently drops the wrapper). ESP-IDF builds keep `nm` in the IDF tools cache
(`xtensa-esp-elf/*/xtensa-esp-elf/bin/`), not under the PlatformIO directory. `putbe-common.yaml` (60 sensors from `putbe-sensors.yaml`, which `gen_sensors.py` writes; four
800 char text sensors flooded every 50 ms, counters as sensors, plus two udp `entity_transport` links) and
`apitest.py HOST OUT` (2 KB receive buffer, 3 x 6 s `pause_reading`, validates every burst state and the final states;
`API_KEY` in the env). Result on #22771: 82 to 159 enqueues per run on a D1 mini and an ESP32, no drops.

`scripts/entity_transport/trcheck.py` compares remote entity values with the sender's published ones over the API on
both boards; it accepts late updates and checks floats by the formula the sender uses, so only values the sender never
published fail. Declare remote entities for both the base and the PR name of the peer so one image serves all four
pairings. Facts from that run:
- Xtensa GCC (lx106 and esp32) defines `__CHAR_UNSIGNED__`; macOS host builds use signed `char`, so a host harness
  can miss a sign bug in byte handling.
- udp `packet_interface` with broadcast between a D1 mini and an ESP32 loses most hdlc acks; unicast `addresses:` still
  resets the reliability session a few times a minute (dev and PR alike). A D1 mini's API can deliver states 5 to 11 s
  late under that load.

## API keepalive timing (#22705)

`scripts/api/keepalive/kaclient.py HOST MODE SECONDS [TAG]` is a raw plaintext API client that times the device side
of the keepalive without a client library: `idle` (Hello, answers every PingRequest, prints the gaps), `mute` (Hello,
reads but never answers; prints when the device closes), `silent` (TCP only, handshake timeout) and `noisestall`
(Noise client hello only). It decodes `HelloResponse` field 5 (`keepalive_interval`), so new wire fields show before
aioesphomeapi has them. `runset.sh HOST PREFIX MUTE IDLE SILENT [noise]` starts one idle, one silent and three mute
clients 2 to 7 s apart: an ESP8266 resets a connect that lands with two others in the same instant. Long runs
overlap all five probes, so set `api: max_connections:` to at least 5 (6 with `noise`) plus any other client; the
ESP8266 default is 4, and a local Home Assistant connects to any new device name it discovers.
`libhold.py HOST SECONDS` holds an aioesphomeapi client (`API_KEY` for Noise); freeze it with `kill -STOP` to make a
real client unresponsive without firewall rules, and set `DEBUG=1` to see the library's own ping times when it runs
from a venv with a client PR installed. To make a device vanish without unplugging it, stop its capture and run
`python -m esptool --port P --after no-reset chip-id`: it stays in the ROM bootloader until reset.

- Measured on a D1 mini and an ESP32: default ping after 60.0 to 60.2 s and drop after 150.0 to 150.3 s; 10 s (before the
  60 s minimum, now a build error) gave 10.0 to 10.3 / 25.0 to 25.4 s; 5 min gave 300.0 to 300.6 / 600.1 to 601.2 s. The handshake timeout was 60.0 to
  60.8 s for plaintext and Noise stalls.
- Default builds were symbol-identical to dev; the api_connection object differed only in `__LINE__` constants.

## Driver pitfalls

- `aioesphomeapi`'s `execute_service` is a coroutine now: without `await` the action silently never runs.

## Entity, device and area lists A/B (#23234, #23242)

For changes to how entities are registered or stored. `scripts/app_lists/`: `entities.yaml` (template entities of 17
types on the main device and two sub-devices in three areas) plus `net.yaml` (Wi-Fi, plaintext API, web_server v3,
OTA, heap sensor), with `app-lists-d1.yaml` as the platform example (an S3 build only swaps the platform block).

- `drive.py HOST OUT drive` writes the API listing (device_info with devices and areas, every entity) to
  `OUT-list.json` and the dump_config log to `OUT-dump.txt`, then sends 15 commands and waits for each state. Diff the
  listing of base and PR with the device name masked.
- `web.sh HOST OUT` saves `GET /` and 8 s of `/events`; `evnorm.py OUT-events.txt` keeps the first event of each
  entity in order with values masked. `ents.sh CAPTURE` keeps the dump_config entity lines of a serial capture.
- Sizes: the build's RAM and Flash lines, `esphome::App` from `nm -S`, where the lists landed from `objdump -t -C
  firmware.elf` (`.irom0.text` on ESP8266, `.flash.rodata` on ESP32).
- The test board's first boot after flashing can join Wi-Fi and not answer ARP; a serial reset fixes it. On a weak
  link give the drivers 15 s for each state.
- Results: https://github.com/esphome/esphome/pull/23234 and https://github.com/esphome/esphome/pull/23242

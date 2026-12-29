# usb_audio

## USB audio on the Waveshare ESP32-S3-ETH (#21081, #11728)

`templates/usb-audio-waveshare-s3-eth-dut.yaml`: ESP-IDF, PoE, logs over the API on Ethernet (the native USB port is
the host port, so there is no console), `usb_audio` hub, a 48 kHz 16-bit microphone, a 48 kHz 24-bit speaker (many
speakerphones offer only 24-bit; a wrong format logs the device's alternates), buttons for capture start and stop,
a non-blocking beep fed from an 8 ms interval with `play(buf, len, 0)` (a blocking `play()` on the main loop trips
the task watchdog), and a status interval with mic bytes, speaker state and heap. Drive the buttons with
`scripts/api_button.py IP KEY press "Beep"`. Expect 192 kB/s microphone bytes and the FIFO split
RX 80 / NPTX 16 / PTX 104 in the build's `defines.h`; with the balanced split the 294-byte OUT pipe is refused
(`EP MPS (294) exceeds supported limit (128)`). A device whose OUT endpoint is larger than 600 bytes cannot be
claimed on an S3 at all.

## Music Assistant through sendspin

`templates/usb-audio-sendspin-s3-eth-dut.yaml` overlays the template above with the Apollo CAST-1 wiring: resampler
speakers into a mixer whose inputs never time out, `speaker_source` media player with the sendspin source, and
`sendspin: unpaired_access: true`. A `media_player: platform: speaker` is not a media-source consumer and gives
"Player over its buffer", no audio. Music Assistant finds the device by mDNS within 15 s of boot.

Read the result from the device, not only by ear: sendspin's sync task logs `Lost sync (N us off)` (DEBUG, tag
`SsSync`) for every correction over 5 ms, a positive N inserts that much silence, and each one is an audible click.
For the chunk lead histogram, edit the managed library in the build directory,
`.esphome/build/<name>/managed_components/sendspin__sendspin-cpp/src/sync_task.cpp` (an `SS_LOGD` before the
late-chunk skip in `decode_chunk()` printing the chunk's lead against `new_audio_client_playtime`), update only that
file's `size` and sha256 `hash` in the component's `CHECKSUMS.json`, and compile again; deleting `.component_hash` or
recomputing it makes the manager refuse or refetch. Check the edit is in the image with `strings firmware.ota.bin`.
A lead below -5 ms makes the library skip the whole chunk; an I2S speaker keeps it within 0.1 ms of zero, which is
the figure a USB speaker has to match.

Gotchas: wait two minutes after a reboot before the measured stream (safe mode's boot counter write stalls the cores
for about 140 ms once, 60 to 75 s after boot); with the serial console on, a DEBUG log line per report saturates
UART0 and trips the task watchdog, so use `logger: baud_rate: 0` and the API log; two overlapping `esphome logs`
captures double every count; and every audio test must include a pause and resume cycle, since a stream end that
leaves less than one transfer parked in the driver was what hung the speaker after #11728 merged.

## Controls

Apollo CAST PRO-1 (`templates/cast-pro-1-sendspin-control.yaml`): `Core.yaml` next to it is
`Integrations/ESPHome/Core.yaml` from ApolloAutomation/CAST_PRO-1, which also defines the `version` substitution.
Keep its framework log level at ERROR (DEBUG floods driver output and trips the watchdog); the package reboots itself
into Ethernet-only once it sees a link and appends the MAC suffix to the name. `wifi: enable_on_boot: false` keeps
sendspin off Wi-Fi.

Nabu Casa Connect AUX-2 (a pre-production unit): build from `packages/aux-2-pre-prod.yaml` at NabuCasa/aux-2 commit
283f2e64 (dropped in bde41e01), not the public `aux-2.yaml`, whose W5500, codec and I2S pins differ (the public one
reads W5500 chip ID 0x00 and fails the codec's I2C writes). Point its local `external_components` source at
`github://NabuCasa/aux-2@main`. Templates `aux-2-preprod-stock-dut.yaml` (I2S codec) and
`aux-2-preprod-usb-audio-dut.yaml` (the USB speaker as the mixer output via `!extend mixing_speaker`). The console is
the CH343 (1a86:55d3); first flash over it, OTA after. Forcing the Wi-Fi flag off with `restore_value: no` boot-loops
when Ethernet fails, so let the package switch itself.

## Volume change stall (issue #23322, #23358)

`scripts/usb_audio/i23322/`: the reporter's chain (Sendspin media source -> `speaker_source` -> mixer with two inputs
-> USB speaker at 48 kHz 24-bit) on the Waveshare ESP32-S3-ETH with logs over the API. A 24-bit speakerphone stalled
in under 5 volume changes on 2026.11.1 and dev. No Music Assistant is needed: `../ssserve.py URL --play S [--pcm F]`
is a one-client Sendspin server (aiosendspin 11.0.0) that dials `ws://<ip>:8928/sendspin` with discovery off, so
other players are left alone, and the stream starts `speaker_source` by itself. With no `--pcm` file it sends a
1000 + 1500 Hz tone. `../volhammer.py` sends random API volume changes (0.2 to 5 s apart, steps and jumps, optional
mute and pause) and with `--stop-on-idle` stops when the player leaves PLAYING. Acoustic monitor (optional): a USB
microphone near the speaker, `../micrec.sh NAME S out.wav` (macOS avfoundation) then `../tonetrace.py out.wav` (FFT
bin over the local floor, 12 dB threshold; a quiet room gives about 2 dB, playback about 39 dB). Its sample count can
fall short of the wall time, so use it for "tone present or absent", not for sub-second alignment.

Copy the kit and `secrets.yaml` (`api_key`) into a scratch directory; the runners write their files to the current
directory and take `ADDR`, `API_KEY`, `PY` and `MIC` from the environment (`lib.sh`). `run.sh LABEL SECONDS COUNT`
runs the stream, the API log (`scripts/ble_conn_interval/apilogcap.py`), the monitor and the hammer on `repro.yaml`.

- Cause: the speaker counted a write in `ring_bytes_` before `enter_driver_()` waited out a volume control request;
  TX_DONE events of parked transfers subtracted from the count meanwhile, the write timed out and `fetch_sub`
  wrapped the count, so the speaker never wrote again.
- A resampler in place of the mixer did not convert 16 to 24 bit at the same rate ("Audio format ... does not match
  the USB stream"), so a no-mixer variant needs another setup.

Fix test kit (#23358): copy `esphome/components/usb_audio` of the tree under test to `ext/components/` and run
`instrument.py` inside the copy (its anchors follow the PR at 03df47d; adapt them to another head). `cases.yaml` calls
its `debug_dump()` once a second and has the case buttons: stop and start in one pass, start then stop, finish with a
mute and a volume change, a volume gate (a control request holding the driver while the mixer's write waits) then
stop, start and finish, and finish alone. `patch_uac.py BUILD/managed_components/espressif__usb_host_uac` exposes the
driver's real TX ring fill and park count and fixes `CHECKSUMS.json`; run it after the first compile of a build
directory and again before every rebuild (the first link after a fresh managed component fails on the missing
symbol, the second links). `presses.sh LABEL "Button" N ...` presses buttons during a stream, `finishcase.sh LABEL`
(`BTN`, `N`) presses during a stream and then plays a fresh one (pass: mixer "Stopped" at the end and the second
stream heard), `cycles.sh LABEL N PLAY_S GAP_S` covers stream ends and `ssserve.py --starve-every/--starve-ms` starves
the source; `soaksum.py`, `presssum.py` and `endtimes.py` summarize a capture.

- The USB speaker stays RUNNING after a stream end by mixer design; judge with `speaker_mixer: Stopped`.
- A `stop()` of the USB speaker during mixer playback hung the mixer before #23358.
- The Anker S330 offers only 48 kHz.

## Sendspin source (microphone upload) and its codec (#23649)

`scripts/sendspin_source/` (README): `sssrc.py` receives the source stream with aiosendspin 12.0.0 (11.0.0 also has
the source role; 12 renamed `trust_unpaired` to `approve_unpaired(client_id, approved_roles={"source"})`, and without
the `source` family the role never activates). Music Assistant connects to every sendspin build within seconds; dial
with `for_playback=True` and pre-approve the client id (`--approve`), or admission keeps Music Assistant ("reject
incoming (keep admitted)"). `--codecs pcm` drops FLAC from server/hello to test the client's fallback. The S3 loopback
signal (`tonegen.hpp`) makes every frame checkable bit-exactly.

- Over Wi-Fi, FLAC used 78 kB/s (counter and tone) or 60 kB/s (quiet room on the BOX-3) with no lost frames. 48 kHz
  stereo PCM (192 kB/s) overflowed the device's 500 ms capture buffer and lost 5 to 23 % of the audio on the PR and on
  dev alike.
- FLAC encoding costs about 7.5 % of one core (the SsSrc task at 9.6 to 10.2 % against 2.0 to 2.4 % for PCM).
- aiosendspin 12 logs "client/hello sent the removed source@v1_support" for sendspin-cpp 0.10.0 (tolerated) and twice
  dropped one FLAC chunk at stream start as "more than 1.0 s ahead of real time".

## Speaker IDLE and drain() on the ESP32-P4 DEV-KIT (#23710)

`scripts/usb_audio/idle_p4/`: a USB speakerphone on the P4 DEV-KIT's high-speed host port, so the console stays on
the UART0 bridge (2 Mbaud), unlike the S3 in host mode. `base.yaml` (P4, IP101 Ethernet, hex PSRAM at 200 MHz,
`usb_audio` hub) wraps `uac_host_device_start/stop/suspend/resume/write` at link time. `ua.hpp` logs every stream op
(`UAC suspend t=`), silence written by anything but the bench writers (`PADW`, the speaker's tail or finish padding),
a 1 ms state monitor per speaker (`ST`, and `PO` for `is_played_out()` when the build has it), the frames the USB
speaker reports as played, and `PGAP` (silence between played batches, from each report's finish time minus its
frames). A report's finish time includes the tail or finish padding in its transfer, so the last batch of a stream
shows a `PGAP` and a `last_play` up to one transfer (3 ms by default) late; ignore gaps under one transfer there.

- `rcommon.yaml`: speaker_source -> resampler (16 to 24 bit) -> USB speaker, so `drain()` reaches the USB speaker.
  `mcommon.yaml`: the speaker_idle chain (resampler -> router -> mixer inputs -> mixer -> USB speaker). API actions:
  `beep` (target 2 writes 24-bit audio straight into the USB speaker; end none, drain, finish or stop; optional second
  write N ms after the end call), `usbcall` (finish or stop on the USB speaker), `route`, `mark`.
- `run.sh NAME PHASE[*N]...` compiles, uploads, captures with `--reset` at 2 Mbaud and runs `drive.py`; it fails when
  the USB speaker does not enumerate. Media: the
  `speaker_idle/mkmedia.py` set converted to FLAC and served over HTTP (`BASE`).
- `an.py CAP...` prints per phase the USB speaker's state path, the UAC ops, frames written vs played and the end
  state's time after the last played audio; `total.py` checks written plus media frames against the played total
  (exact on both builds), `padan.py` splits padding writes around the end call and the second write, `pgan.py`
  lists played-batch gaps, `gapan.py CAP PHASE [MIN_MS]` the track-to-track gaps (batch silences of at least
  MIN_MS, default 50).
- The resampler stops and starts the USB speaker on a 44.1 to 48 kHz input change, on dev and the PR alike.
- `uac_host_device_set_volume ... device not ready or active` at the first volume command while stopped happens on
  dev too.

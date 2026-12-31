# voice_assistant

## Voice PE late TTS start (#19408)

Only the subscribed client (Home Assistant) may send `VoiceAssistantAnnounceRequest`, so both builds carry
`scripts/voice_announce/slow-announce.yaml`, a template button that calls `id(va).on_announce(msg)` with
`start_conversation = true` and a URL on the host. `drive.py HOST KEY DELAY OUT` serves a FLAC (WAV as `audio/wav`
is rejected by micro_decoder) only after DELAY seconds, presses the button and timestamps the device logs. It
holds the voice assistant subscription throughout, since without a subscriber the device drops the announcement
state at once. It imports `va_common.py` from `scripts/voice_wake_word_audio/`, so keep the two directories side
by side.
`run.sh DEVICE LABEL=CONFIG=TREE...` builds, OTAs and runs both builds twice. The player gives up after 6 header
attempts of 5 s.

## Fake Home Assistant voice pipeline on the S3-BOX-3 (#22782, #22848)

`scripts/voice_fake_ha/` needs no real Home Assistant pipeline. `common.yaml` is an S3-BOX-3 voice config (shared
`i2s_audio` bus with `full_duplex: true`, ES7210 mic, ES8311 speaker with the amp on GPIO46, `speaker_source` player
with one `audio_http` announcement source, 16 kHz mono). Every `voice_assistant` automation logs `vat ... t=<millis>`
and keeps a count, and a 16 ms interval logs each `is_running()` edge, so timings on dev (which may lack a trigger)
still come from the device. Buttons `va_start`, `va_start_cont`, `va_stop`, `va_counts`, `va_start_cut`; the number
`idle_restarts` lets `on_idle` call `voice_assistant.start` N times. Give the build its own Noise key
(`api_key_va` in secrets) so Home Assistant cannot take the subscription.

- `fakeha.py HOST TTSBASE CASE [N]` (env `API_KEY`) answers each start with API audio and sends the event script for
  the case (no TTS, streamed or TTS_END URL, chained starts, continuous mode, stop while the URL is held, a late or
  header-only response, disconnects at several points; the docstring lists them). It talks through a local TCP relay
  so the `cut` case can hold the device's FIN back. `RUN_END_DELAY` is the gap between TTS_END and RUN_END,
  `CHAIN_SCRIPT` the script for chained starts and `RESTART_DELAY` (default 4 s, past the 3.0 to 3.6 s loop block
  below) the gap before the restart. `RESTART_DELAY=1 EXPECT_DROP=1` probes that block: the restart is pressed
  without waiting for the stop signal and reported as dropped (seen on both builds) or honoured instead of failing.
  The restart is timed from the stop press. `full`, `fullend`, `stoptts` and `chain` with `CHAIN_SCRIPT` `full` or
  `fullend` (`RUN_END_DELAY` under 2 s) fail a run whose TTS URL `ttssrv.py` never served (`TTS_LOG`, its log);
  `stopearly` fails without a stop request, `cont` on start requests after its stop, the stop and restart cases
  without a `REQ` for the held URL, and the streaming stop cases without the device's stop signal within 5 s (it
  follows the loop block below). `run.sh` also fails on a panic, a reboot after the first start, or a `cut` repeat
  without its `CUT fd=` line followed by `Packet write failed`.
- `ttssrv.py PORT www LOG`: `/ok/`, `/hold/N/` (no headers for N s), `/h404/N/`, `/hdr/N/` (chunked headers at once,
  body after N s); `run.sh` writes `www/tone.flac` with ffmpeg (1.5 s of 440 Hz, mono 16 kHz FLAC).
- `run.sh NAME CASE[:N]...` (env `TREE`, `PORT`, `API_KEY`) flashes over USB, captures serial and runs the cases;
  `suite.sh NAME` runs the non-streaming cases in phases with one capture each (run the streaming and held-TTS cases
  with `run.sh`). `an.py CAP` prints one row per start command:
  on_idle, on_end and on_error counts, mic starts, stop to idle, restart after stop, media player states, loop blocks,
  and an `order=` string (R request, r RUN_START, e RUN_END, E on_end, I on_idle, S stop, X error, D disconnect).
- `speaker_source` reports ANNOUNCING once its decoder starts, which needs the response headers (the file type), not
  audio: `/hold/N/` keeps the response in URL_SENT (that stop path), `/hdr/N/` announces at once (the PLAYING stop
  path). The `speaker` platform player announces as soon as the fetch starts, so both are PLAYING there. The
  `MP state=` trace in `an.py` shows which path a run took.
- Send failure on hardware: a plain disconnect never makes `send_message` fail (the loop sees the client gone first,
  and the host closes on the device's FIN within about 15 ms). `vacut.hpp` shuts down the send side of the accepted
  API socket (`lwip_shutdown(fd, SHUT_WR)`) right after the start command, and the relay holds the FIN 4 s: the start
  request write fails with errno 128 while the client is still registered. Do not subscribe to logs on that
  connection (the first log send fails instead).
- A RUN_END later than the device's 2 s fallback lands on the next request: 4.3 s after TTS_END it hit the chained
  request's mic stream and stopped it.
- Seen on dev (2026-11): stopping the `speaker_source` player while `audio_http` waits for response headers blocks the
  loop 3.0 to 3.6 s (`Cancelled while fetching headers`); commands pressed meanwhile are handled after it.
- Results: https://github.com/esphome/esphome/pull/22782#issuecomment-7146899021,
  https://github.com/esphome/esphome/pull/22848#issuecomment-7146899666 and
  https://github.com/esphome/esphome/pull/22782#issuecomment-7149109876

The wake word audio flow is in [`speaker.md`](speaker.md).

# speaker

## Media player pipeline tasks (#21203)

The `speaker` media player platform (`speaker/media_player/`) creates `ann_read`, `ann_decode`, `med_read` and
`med_decode` FreeRTOS tasks on every play and deletes them after a stop. The AUX-2 and sendspin packages use the
`speaker_source` player instead, which has its own pipeline and never runs that code, so a test of
`speaker/media_player/*` has to swap the player: `templates/aux-2-preprod-speaker-player-dut.yaml` removes the
package's `external_media_player` with `id: !remove` and adds a `speaker` platform player on the package's resampler
speakers, plus a "Task names" button whose lambda calls `xTaskGetHandle()` on the four names and logs internal free
heap. Serve FLAC files from the host (`ffmpeg -f lavfi -i "sine=frequency=440:duration=90" -ac 2 -ar 48000 -c:a flac
media90.flac`, a 3 s mono one for announcements, `python3 -m http.server 8765 --directory www`); `audio_http`
refuses WAV and MP3. `scripts/speaker_media_player/cases.sh HOST KEY MEDIA_URL ANN_URL CAPTURE LABEL` runs three
cycles through `drive.py` (`play:URL | ann:URL | stop | press:NAME | wait:S` on one API connection) with the probe
pressed idle, during media, during the announcement, after it and after the stop. Pass: idle none, media `med_*`
only, announcement all four, after stop none, every cycle. API commands land a second or two late over Wi-Fi, so read
the probe against the `State changed to` lines rather than the driver's timestamps. Internal free heap after a stop
moved by 2.5 kB between two boots of the same build, so a heap delta needs more than one boot per build. Results:
https://github.com/esphome/esphome/pull/21203#issuecomment-6299581943

## Streamed TTS with a pause (#21090, #21091)

Home Assistant streams TTS while it is still being generated, so the player must start on the first part instead of
waiting for the whole file. `scripts/speaker_tts_pause/`:
- `mk.py INTRO_AUDIO CONT_AUDIO www/s1.flac` builds one 48 kHz mono FLAC stream (the intro padded to a 4096-sample
  frame boundary, then the continuation) and writes the byte offset of the split to `s1.flac.cut`. Make the intro
  with any TTS, e.g. `say -o intro.aiff "..."` on macOS; build a short one (`s1`) and a long one (`s2`).
- `srv.py PORT www` serves the file chunked: the header and intro at once, then it holds the connection open for
  `PAUSE` seconds (8), then the rest.
- `tts-common.yaml` swaps the AUX-2's `speaker_source` player for the `speaker` platform player and counts played
  frames with `add_audio_output_callback` on both resampler speakers into the counters in `frames.h` (one `[frames`
  log line per change, read over serial with `--ms`). Its `on_boot` must be a list entry: a dict `on_boot` replaces
  the package's list and the AUX-2 never starts Wi-Fi or Ethernet.
- `run.sh LABEL=TREE...` flashes each build and drives two short-intro and two long-intro announcements and one
  media play through `scripts/speaker_media_player/drive.py` (set `DRIVE` when running from a scratch copy); `an.py`
  prints first audio, the server's send times and how much of the intro played before the rest arrived, per request.
  A request fails when it never played the whole intro or stopped short of 95 % of the stream.

Before the two PRs the player waited for the rest of the stream (8.2 s) for both a 22.5 KB and a 50 KB intro; with
both it starts at about 1 s.

## Voice PE wake word audio (#21885)

`scripts/voice_wake_word_audio/va.py HOST KEY OUTDIR accept,reject,timeout` stands in for Home Assistant
(aioesphomeapi 46.27.0 or later, `wake_word_audio=True`), answers each run by mode and saves both channels as WAV;
`locate.py OUTDIR` finds the played phrase in them by envelope cross-correlation against `wake16k.wav`.
`run.sh HOST TAG [ROUNDS]` runs reject and timeout rounds while playing the phrase every 9 s, starting once `va.py`
is READY. `va.py` fails a START before READY or during a run, and `run.sh`, `stale.py` and `mww.py` fail at once
when the player fails or hangs for 30 s.

- Give the test build its own API key so Home Assistant cannot hold the voice assistant subscription.
- Make the phrase with any TTS (`say -o wake.aiff "Okay Nabu"`, then `ffmpeg -i wake.aiff -ac 1 -ar 16000
  wake16k.wav`) and play it from the host near the device (`PLAY`, default `afplay`). On macOS the terminal needs
  audio permission first; before that `afplay` hangs.
- The PE mute switch only mutes samples. To stop microWakeWord, add `mww-buttons.yaml` (template buttons calling
  `micro_wake_word.stop` and `start`); `mww.py` checks that no run starts while it is stopped.
- Stale clip check: `stale.py` says a spoken marker word (`marker.aiff`), stops microWakeWord for 3 s, starts it and
  says the wake word; `stalean.py` measures loud audio before the phrase in each clip and exits 1 above
  `MAX_LOUD_MS` (default 100). The loud level has no default: calibrate `LOUD_LEVEL` on each setup from the phrase
  and pre-phrase peaks it prints (a run without it prints them and fails), somewhere between room noise and the
  marker's peak. A trial whose phrase peak is under twice `LOUD_LEVEL` fails as too quiet to judge. A steady 1 kHz
  beep never reaches the PE stream (the XMOS processing removes it), so the marker has to be speech.

## S3-BOX-3 wake word reload (#22781)

`scripts/mww_reload/`: `common.yaml` is an S3-BOX-3 voice config that works: one `i2s_audio` bus (LRCLK 45, BCLK 17,
MCLK 2) with `full_duplex: true` (without it the speaker logs "Parent bus is busy" while the mic runs), ES7210 mic on
GPIO16 (stereo, channel 0 to microWakeWord), ES8311 speaker on GPIO15 with the amp enable on GPIO46, and a `speaker`
media player with on-device WAVs (`mkwav.sh`). microWakeWord does not start by itself: `micro_wake_word.start` in
`on_boot`.

- Stimulus: the BOX plays the WAV on its own speaker (no echo cancellation, so the mic hears it): `okay_nabu` 10/10 at
  about 1.1 s latency at volume 0.6. Sound from the host computer's speakers never reached the mic (flat -52 dBFS on
  passive `sound_level` sensors).
- `mwwpeek.hpp` reads StreamingModel's protected stream state (stride step, pending score, loaded, warm-up) through
  member pointers formed in a StreamingModel subclass (WakeWordModel is final), logs the step sequence for 250 ms
  after each enable that reloads the model (an enable of a loaded model only logs `reload=0`) and the state kept after
  an unload.
- `drv.py HOST baseline|cycles|silent|warm|switch|startstop ...`, `runall.sh HOST OUT [soak]` and `an.py CAP DRV` (per
  phase counts, phases split by the driver's PHASE lines on the same clock; a failed phase is marked `FAILED`). The 1 ms poller misses step values when
  features arrive in a burst or the model loaded before the first sample; such a sample is logged `INCONCLUSIVE`, not `EARLY`, so count partial strides from the
  step logged after the unload.
- Results: https://github.com/esphome/esphome/pull/22781#issuecomment-7146284368

## FLAC stream changes without a DAC (#22878)

`scripts/flac_stream_changes/`: `flac-dut.yaml` is a Waveshare ESP32-S3-ETH `speaker` media player (resampler, mixer
and `i2s_audio` on spare pins GPIO16/17/43 with no DAC attached, Ethernet only) with frame counters on both resampler
speakers and a 1 s heap probe line. No DAC or speaker is needed: the counters show what was played. `run.py HOST
BASEURL LABEL [formats|switch|leak]` (API_KEY in the env) plays each format to the end, sends 12 URL changes mid play,
6 stop and play rounds, 5 announcements over music and 20 full plays; serve the FLAC files it names with any HTTP
server. The files are not in the repo; make them from any source clip with ffmpeg. The name gives channels (`s`
stereo, `m` mono), sample rate in kHz and FLAC block size (`b4096`), `_24` is 24-bit; for example
`ffmpeg -i src.wav -t 10 -ac 2 -ar 44100 -c:a flac -frame_size 4096 s44b4096.flac`, `-c:a libmp3lame` for `s44.mp3`
and plain `s44.wav`. Use about 10 s per file, 30 s for `long.flac` and 2 s for `ann.flac`. `an.py CAPTURE` counts errors and crashes and summarises the heap, `plat.py CAPTURE` prints the frame deltas
between idle periods.

- The 20 full plays plus the last play of the switch phase sum to an exact frame count for a given file set, so two
  builds compare exactly.
- The speaker media player rejects 24-bit audio on dev (16-bit only).

## FLAC decode benchmark on the device (#22990)

`scripts/flac_stream_changes/flacbench.hpp` (an `esphome: includes:` header) decodes four FLAC clips embedded in
flash with `.incbin` through the same calls as `AudioDecoder::decode_flac_()`: `RAMAllocator` input and output
buffers, output resized after `HEADER_READY`. It runs in its own task (core 1, priority 5), times only `decode()` and
logs `RES r<round> <file> ... rtf X fnv H ... used_dram/used_iram/used_ps` (what the decoder took from each heap),
then `BENCHDONE`. Set the clip directory with `-s media /absolute/path` (the configs pass it as the `FB_MEDIA` build
flag). The config needs `audio: codecs: flac:`; `buffer_memory: internal|psram` picks the micro-flac Kconfig.

- `bench-esp32.yaml` runs five rounds 3 s after boot on an ESP32 with no network (serial log). `bench-s3.yaml` is
  `flac-dut.yaml` plus a "Flac Bench" button (`bench-button.yaml`); `flow.sh NAME YAML TREE yes|no` (env `HOST`,
  `BASEURL`) uploads it over the network, logs over the API with `apilogcap.py`, runs the `run.py` flow when asked
  and then `PRESSES` bench presses; `NOFLASH=1` and `KEEP=1` append to the capture.
- Clips: `tools_extract.py HEADER OUT` pulls the public domain orchestral FLACs out of micro-flac's
  `examples/decode_benchmark/main/test_audio_flac*.h`; cut 3 s with ffmpeg (mono with `-ac 1`) and encode with
  `flac -5 -b 4096` into `s16`, `m16`, `s24` and `m24.flac`. Reference hashes: decode with
  `flac -d --force-raw-format --endian=little --sign=signed` and take FNV-1a over the bytes, one `name length hash`
  line per clip. `sumbench.py HOST_FNV CAPTURE...` checks every run against them; `cmp.py PR BASE` gives the PR
  against base median and best real-time factor.
- `plat.py CAPTURE --exact` gives the final play plus 20 plays frame count from the `run.py` flow probes without
  reading plateaus by hand.
- Noise: an ESP32-PICO-D4 with no network in the config repeats to 0.05 %; an S3 on Ethernet with PSRAM varies a
  few percent per run, so pool about 45 runs per build over alternating boots. On micro-flac 0.3.1 an ESP32
  without PSRAM put 32 KB of decoder buffers in IRAM (16-bit stereo 16.2 times real time); 0.3.2 puts them in DRAM
  (34.1 times).

## Media player state triggers, PR against dev (#23354)

Give every trigger (`on_state`, `on_idle`, `on_play`, `on_pause`, `on_announcement`, `on_turn_on`, `on_turn_off`) two
automations: one with only a lambda, and one with a `delay` or `wait_until`, which goes through the Automation object.
Count the raw `add_on_state_callback` calls too, and check each run on its own: the trigger lines must match exactly
what the published states imply.

- The speaker media player's state sequence differs between runs of the same build: after an announcement over music
  the media sometimes does not resume, and an announcement while idle can outlast the next step. Compare only runs
  with the same state sequence.
- The template alarm control panel is a deterministic reference for the same check: its logs were identical across
  builds and runs on an ESP8266.

## Speaker IDLE stack, I2S loopback without jumpers (#23634 to #23640)

`scripts/speaker_idle/` runs on any bare ESP32-S3 with PSRAM. `common.yaml` is speaker_source (media and announcement
`audio_http` sources with `buffer_size: 400000`, so a whole file fits and a Wi-Fi stall cannot underrun mid-track) ->
resampler -> router (two mixer inputs) -> mixer -> i2s_audio TX on GPIO4/5/6, plus an `i2s_audio` microphone in
secondary mode on the second I2S port. No jumpers are needed: `spkidle.hpp` connects the RX port's BCK, WS and SD inputs
to the TX pads through the GPIO matrix every 1 ms (`set_loopback(rx_port, 4, 5, 6)`; each TX start makes the pads
output only, so the input enable has to be set again). `example.yaml` is the per-run file (`name`, `i2s_timeout`,
`mx_timeout`).

- The microphone callback (`capture_time_us` is the DMA time) logs `SEG start/end/peak/rms/f` per tone burst, `CLICK`
  for the end marker and `CLK gap/off` when BCLK stops (no capture data means the hardware stopped). A 1 ms monitor
  task logs `ST <speaker> A->B t=`, `IDL` (`is_played_out()`, or `is_idle()` on older heads, picked through a
  requires-expression) and `VOL`.
- API actions: `mark`, `beep` (tone, 50 ms gap, 10 ms 2 kHz click, then none, drain, finish or stop; drain falls back
  to finish on trees without it), `beeprate` (44100 makes the resampler task run) and `route`.
- `mkmedia.py DIR` writes the test set (tones with the click marker, one at 44.1 kHz) as WAV; `audio_http` wants FLAC,
  so convert with `flac -f DIR/*.wav` and serve the folder with `python3 -m http.server`.
- `drive.py HOST BASEURL [PHASE...]` waits for the player state (leave IDLE, then IDLE again) instead of fixed sleeps.
  Phases: beep_none, beep_resume, beep_drain, beep_finish, media_two, rate_change, c44_alone, ann_after_media,
  ann_in_tail, mixer_concurrent, router, stop, gaps, plus mixer_conc_none, router_idle, beep44_none and beep44_drain.
- `run.sh NAME [PHASE...]` (env `TREE`, `PORT`, `DEVICE`, `BASE`) uploads, captures and drives. `metrics.py CAP...`
  prints the IDLE and STOPPED margins after the click, track gaps, announcement volume and router lag, and
  `quality.py CAP...` source errors, mid-track dropouts and media phases with missing or split audio (exits 1; rerun that capture).
- Volume 0.5 is about -24.5 dB of software gain. IDLE came 11 to 23 ms after the last click sample on the i2s speaker
  (one DMA buffer plus a loop), the mixer input 2 to 16 ms after that, the resampler 1 to 3 ms after its input and the
  router 1 to 3 ms after its output. Gaps between tracks are mostly the HTTP fetch (200 to 400 ms); pool nine or more
  runs per build.
- Never run a writer task at a higher priority on the loop core: `play()` returning 0 at once spins and starves the
  loop ("api took a long time"). The kit's task runs at priority 2 on core 0 and sleeps 5 ms on a zero write.
- Do not stream from two boards at once on a busy network. Stopping the player while `audio_http` waits on a stalled
  socket holds the stop about 1.5 s (same on dev).
- On dev, an announcement sent while the media speaker still plays out gets no announcement volume by design; wait
  until the click has played to test the volume.

## rtttl sharing a speaker with speaker_source (#23650)

The speaker_idle kit with the router removed (a router fixes two channels, so 16 kHz mono media cannot pass) and rtttl
on the media resampler. Media at 16 kHz mono leaves the resampler idle in rtttl's format; 48 kHz stereo media leaves it
idle in another one. A song with a rest after every note (`d=8,o=5,b=150:c,p,d,p,...,c6`) gives one `SEG` per note,
and the zero crossing frequency lands within 2 % of the NOTES table. On dev (with the IDLE stack) rtttl never hangs on
an idle speaker: `is_running()` counts IDLE, so it writes at once in the speaker's current format (48 kHz stereo makes
every note 1/6 as long at 6 times the pitch), skips its gain, and writes into media that is still playing.
speaker_source does not restore its own volume after rtttl set the gain (same on dev). Capture with `--reset`: after
`esphome upload` the S3 USB console can stay silent to a plain open.

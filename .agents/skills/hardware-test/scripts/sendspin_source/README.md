# Sendspin source (microphone upload) kit

- `sssrc.py`: one-client Sendspin server that receives the source stream (aiosendspin 12.0.0 in its own venv, plus
  `av`, `pillow` and `numpy`). `--codecs flac,pcm` or `pcm` sets `source@v1_support` in server/hello (`pcm` only makes
  a FLAC client fall back). `--approve CLIENT_ID` pre-approves the client with `approved_roles={"source"}` before
  dialing; it is needed when Music Assistant already holds the device (admission prefers the incoming connection only
  if its first activate has playback). Learn the id with a first run without `--approve`. Writes `OUT-N.wav` and
  `OUT-N-chunks.csv` and prints START and END lines.
- `tonegen.hpp` + `s3common.yaml`: any bare ESP32-S3; I2S1 TX on GPIO4/5/6 loops into the I2S0 secondary microphone
  through the GPIO matrix. Right is a frame counter (period 65520), left a 1 kHz sine plus hash noise, so
  `srccheck.py --pattern` checks every frame bit-exactly. `dma_desc_num` 16 x 480 and writer priority 18: with the
  default ring a starved writer replays old DMA buffers and looks like stream reordering. STAT and CPU lines (run time
  per task) every 5 s; `statsum.py` averages them.
- `boxcommon.yaml`: ESP32-S3-BOX-3 ES7210 microphone at 48 kHz stereo with the same stats.
- `runcase.sh LABEL PORT DEVICE CLIENT_ID CODECS SECONDS [CYCLES]` (env `PY`, `SSPY`, `PATTERN=1` on the S3 loopback):
  serial capture, `sssrc.py` and `srccheck.py` per recording. `flash.sh NAME PORT` writes the factory image and captures the boot.

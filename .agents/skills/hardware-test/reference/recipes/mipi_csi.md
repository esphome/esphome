# mipi_csi (ESP32-P4 MIPI-CSI camera)

Used on esphome#19480 (Waveshare ESP32-P4-WIFI6 with an OV5647). Kit in `scripts/mipi_csi/`: `csi-base.yaml` (board,
esp32_hosted, PSRAM, debug heap and PSRAM sensors), `csi-cam.yaml` (camera with a log line on every trigger),
`runvar.sh NAME YAML PORT [SECS]` (upload one variant, boot capture, 3 single images, a timed stream) and
`camdrv.py`.

## Flow

1. Detection first: flash a minimal build and look in the boot log for `Detected Camera sensor PID=0x5647` and the
   i2c scan (0x36). If either is missing, stop: the ribbon (contacts, latch, CSI against DSI connector) is the usual
   cause.
2. One build per resolution (`resolution:` limits which esp_cam_sensor formats are compiled in); without
   `resolution:` the driver's default is used (OV5647: 800x800 RAW8 50 fps). Give each variant its own `name:`.
3. `camdrv.py HOST single N OUT` saves N JPEGs from `request_single_image()`; `camdrv.py HOST stream SECS OUT [renew]`
   re-requests the stream every 2 s (the API stops a stream 5 s after the last request), counts `CameraState` frames,
   writes `frames.txt` timestamps, prints SENS lines from the debug sensors, then waits 8 s for `on_stream_stop`.
4. Check the frames with `file`, Pillow mean and standard deviation, and look at one. Flip: build each setting and
   flash them back to back without moving the camera.
5. Soak: a 600 s stream on the default build; heap and PSRAM from the SENS lines, resets from the serial capture.

## Results to expect

- 800x800: about 27 KB at quality 40, 6.6 to 7 fps against 10 configured; 1280x960 about 92 KB at 6.5 fps; 1920x1080
  about 132 KB at 3.7 fps; 800x640 about 22 KB at 6.7 fps; 800x1280 about 23 KB at 3.1 fps.
- `on_stream_start` fires on every API stream renewal (the same as esp32_camera); `on_image` also fires on the 10 s
  idle refresh (off in `csi-cam.yaml`, so an idle frame cannot answer a single request).
- A 10 minute soak gave 4,204 frames with a flat heap (about 454 KB internal and 28.4 MB PSRAM free).
- The camera adds about 240 KB of flash and 6.3 KB of static RAM.

## Flash writes while the camera runs (esphome#23497)

- Kit: `csi-nvs-ota-cam.yaml` (camera package plus an "NVS burst" button: 5 preference saves, each followed by
  `global_preferences->sync()`), `nvsdrv.py HOST BURSTS [GAP] [MAX_DROPS]` (keeps a stream open, presses the button and
  flags a hang when NVSBURST is not logged and the API drops; trust the serial NVSBURST count, the API log line is
  sometimes lost), `otaloop.sh NAME YAML SERIAL_LOG [N]` (N OTA uploads while camdrv streams, with the resets the
  serial capture saw during each).
- With `CONFIG_CAM_CTLR_MIPI_CSI_ISR_CACHE_SAFE=y` (dev before the fix) the P4 resets on about 1 in 8 bursts and on
  every OTA: either `rst:0x7 (HP_SYS_HP_WDT_RESET)` or `Guru Meditation ... (Cache error)` in
  `dw_gdma_channel_config_transfer` (in flash) called from `csi_dma_trans_done_callback` (an IRAM interrupt handler).
  The CLI's OTA retry keeps crashing it even after the stream client is gone, because the CSI keeps capturing.
- Over the API, 1280x960 frames (about 154 KB) are bound by Wi-Fi: 0.6 to 3.3 fps on the same build within an hour,
  so a frame rate A/B over Wi-Fi says nothing; use the rate on the device if it matters.

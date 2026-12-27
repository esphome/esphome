# esp32_camera (Waveshare ESP32-S3-ETH with an OV5640)

Kit in `scripts/esp32_camera/`: `cambase.yaml` (package: W5500 Ethernet, octal PSRAM, camera power switch, the
camera on the header pins, stream and snapshot web servers, template numbers for quality, frame size, brightness,
contrast and a PSRAM hog, sensor dump and pin activity buttons, a 5 s heap and frame buffer task stack line),
`diag.hpp` (XCLK, the SCCB readdress, DVP pin activity) and `camdrv.py HOST OUTPREFIX STEPS...` (API driver: quality, frame size, brightness
and contrast steps, timed streams and single images; it decodes each JPEG's size and times resolution changes).

Board facts:
- Camera header: XCLK 3, SIOD 48, SIOC 47, VSYNC 1, HREF 2, PCLK 39, D0 to D7 = 41, 45, 46, 42, 40, 38, 15, 18. PWDN
  is tied to ground and RESET is an RC to 3.3 V, so there is no reset or power-down GPIO.
- GPIO8 switches the camera 3.3 V rail through a P-channel MOSFET: LOW powers the camera, and the gate pull-up keeps
  it off by default. `power_down_pin: GPIO8` only pulls it low 10 ms before the probe, which is not enough. The
  working pattern is a `switch: gpio` on GPIO8 with `restore_mode: ALWAYS_OFF` and `setup_priority: 800`, an
  `on_boot` at priority 700 that waits 1.2 s, and `esp32_camera: setup_priority: 200`. `esphome config` rejects GPIO8
  as both the switch and `power_down_pin`, so it is one or the other.
- The sensor answers on SCCB only with XCLK running, so the i2c scan at boot (before XCLK) finds nothing; that is
  harmless.
- Some OV5640 modules answer on SCCB 0x30 (SCCB ID register 0x3100 reads 0x60) instead of 0x3C. esp32-camera then
  probes them as an OV2640 and reports `Detected camera not supported` (0x106). `cam_readdress()` in the `on_boot`
  lambda starts XCLK and writes 0x3100 = 0x78 at 0x30; the sensor then answers at 0x3C, survives the driver's soft
  reset and `esp_camera_reconfigure()`, and only returns to 0x30 after a real power cycle.
- An SCCB ID that reads fine while every 0x30xx system register reads 0x00 (chip ID included) points at the 1.5 V
  core rail or an unseated ribbon, not at software.
- 640x480 at quality 10 streams at 11 to 13 fps over the API; 2048x1536 works from PSRAM.

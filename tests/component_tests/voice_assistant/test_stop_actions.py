"""Test the C++ generated for voice_assistant.stop and voice_assistant.cancel."""

from collections.abc import Callable
from pathlib import Path


def test_stop_and_cancel_codegen(
    tmp_path: Path,
    generate_main: Callable[[Path], str],
) -> None:
    config = tmp_path / "voice_assistant.yaml"
    config.write_text(
        """esphome:
  name: test-voice-assistant
esp32:
  board: esp32dev
  framework:
    type: esp-idf
wifi:
  ssid: test-network
api:
i2s_audio:
  i2s_lrclk_pin: GPIO25
  i2s_bclk_pin: GPIO26
microphone:
  - platform: i2s_audio
    id: test_mic
    adc_type: external
    i2s_din_pin: GPIO34
voice_assistant:
  id: va
  microphone: test_mic
binary_sensor:
  - platform: gpio
    pin: GPIO0
    id: talk
    on_press:
      - voice_assistant.start:
          silence_detection: false
    on_release:
      - voice_assistant.stop:
    on_double_click:
      - voice_assistant.cancel:
"""
    )
    main = generate_main(config)
    assert "request_start(false, false)" in main
    assert "request_stop()" in main
    assert "request_cancel()" in main

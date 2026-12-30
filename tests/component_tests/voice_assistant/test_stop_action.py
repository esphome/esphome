"""Test the C++ generated for voice_assistant.stop."""

from collections.abc import Callable
from pathlib import Path

import pytest


@pytest.mark.parametrize(
    ("option", "expected"),
    [
        ("", "request_stop();"),
        ("keep_wake_word: false", "request_stop();"),
        ("keep_wake_word: true", "request_stop(true);"),
        (
            "keep_wake_word: !lambda return millis() > 5;",
            "request_stop(static_cast<bool>(millis() > 5));",
        ),
    ],
)
def test_stop_codegen(
    option: str,
    expected: str,
    tmp_path: Path,
    generate_main: Callable[[Path], str],
) -> None:
    config = tmp_path / "voice_assistant.yaml"
    config.write_text(
        f"""esphome:
  name: test-voice-assistant
  on_boot:
    - voice_assistant.stop:
        {option}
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
  microphone: test_mic
"""
    )
    assert expected in generate_main(config)

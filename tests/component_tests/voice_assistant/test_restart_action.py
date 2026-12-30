"""Test the C++ generated for voice_assistant.restart."""

from collections.abc import Callable
from pathlib import Path

import pytest


@pytest.mark.parametrize(
    ("options", "wake_word", "restart"),
    [
        ("{}", 'set_wake_word("");', "request_restart(true);"),
        (
            "{wake_word: okay_nabu, silence_detection: false}",
            'set_wake_word("okay_nabu");',
            "request_restart(false);",
        ),
    ],
)
def test_restart_codegen(
    options: str,
    wake_word: str,
    restart: str,
    tmp_path: Path,
    generate_main: Callable[[Path], str],
) -> None:
    config = tmp_path / "voice_assistant.yaml"
    config.write_text(
        f"""esphome:
  name: test-voice-assistant
  on_boot:
    - voice_assistant.restart: {options}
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
    main = generate_main(config)
    assert wake_word in main
    assert restart in main

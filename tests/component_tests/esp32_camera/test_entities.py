"""Tests for the esp32_camera number entity validation."""

from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE

BASE = """
esphome:
  name: test
esp32:
  board: esp32cam
logger:
psram:
i2c:
  id: camera_bus
  sda: 26
  scl: 27
esp32_camera:
  id: cam
  name: Camera
  data_pins: [5, 18, 19, 21, 36, 39, 34, 35]
  vsync_pin: 25
  href_pin: 23
  pixel_clock_pin: 22
  external_clock:
    pin: 0
    frequency: 20MHz
  i2c_id: camera_bus
  power_down_pin: 32
"""

NUMBER = """
number:
  - platform: esp32_camera
    jpeg_quality:
      name: Quality
"""


@pytest.mark.parametrize(
    ("camera", "valid"),
    [
        ("", True),
        ("  pixel_format: RGB565\n  jpeg_quality: 20\n", True),
        ("  pixel_format: RGB565\n", False),
    ],
)
def test_jpeg_quality_number_needs_jpeg(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], camera: str, valid: bool
) -> None:
    CORE.config_path = tmp_path / "test.yaml"
    CORE.config_path.write_text(BASE + camera + NUMBER)

    assert (read_config({}) is not None) == valid
    assert ("has no effect" in capsys.readouterr().out) != valid

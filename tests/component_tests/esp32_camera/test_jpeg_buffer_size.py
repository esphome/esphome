"""Tests for the validation of the esp32_camera jpeg_buffer_size option."""

from collections.abc import Callable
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

SIZE = "  jpeg_buffer_size: 128kB\n"
RGB565 = "  pixel_format: RGB565\n"
SETTER = "cam->set_jpeg_buffer_size(128000);"


@pytest.mark.parametrize(
    ("options", "is_set"),
    [
        (SIZE, True),
        ("  pixel_format: JPEG\n" + SIZE, True),
        (RGB565, False),
    ],
)
def test_jpeg_buffer_size_accepted(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    options: str,
    is_set: bool,
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(BASE + options)

    assert (SETTER in generate_main(path)) == is_set


def test_jpeg_buffer_size_rejected_for_other_formats(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    CORE.config_path = tmp_path / "test.yaml"
    CORE.config_path.write_text(BASE + RGB565 + SIZE)

    assert read_config({}) is None
    assert "only applies to the JPEG pixel format" in capsys.readouterr().out

"""Tests for the square and HVGA resolutions of esp32_camera."""

from collections.abc import Callable
from pathlib import Path

import pytest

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


@pytest.mark.parametrize(
    ("resolution", "size"),
    [
        ("96x96", "96X96"),
        ("128x128", "128X128"),
        ("240x240", "240X240"),
        ("320x320", "320X320"),
        ("480x320", "480X320"),
        ("HVGA", "480X320"),
    ],
)
def test_resolution_codegen(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    resolution: str,
    size: str,
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(BASE + f"  resolution: {resolution}\n")

    assert (
        f"cam->set_frame_size(esp32_camera::ESP32_CAMERA_SIZE_{size});"
        in generate_main(path)
    )

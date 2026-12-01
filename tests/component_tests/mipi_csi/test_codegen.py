"""Tests for the camera constructor arguments mipi_csi generates for each pixel format."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

CONFIG = """
esphome:
  name: p4-camera-format-test

esp32:
  board: esp32-p4-evboard
  framework:
    type: esp-idf

psram:
  speed: 200MHz

i2c:
  - id: i2c_bus
    scl: GPIO8
    sda: GPIO7

mipi_csi:
  name: Camera
  sensor: SC2336
  resolution: 1280x720
  pixel_format: {pixel_format}
  sccb_frequency: 100kHz
"""


@pytest.mark.parametrize(
    ("pixel_format", "expected"),
    [
        pytest.param(
            "RGB565",
            "0x50424752, 2, JPEG_ENCODE_IN_FORMAT_RGB565, JPEG_DOWN_SAMPLING_YUV422,",
            id="rgb565",
        ),
        pytest.param(
            "RGB888",
            "0x33424752, 3, JPEG_ENCODE_IN_FORMAT_RGB888, JPEG_DOWN_SAMPLING_YUV444,",
            id="rgb888",
        ),
        pytest.param(
            "YUV422",
            "0x59565955, 2, JPEG_ENCODE_IN_FORMAT_YUV422, JPEG_DOWN_SAMPLING_YUV422,",
            id="yuv422",
        ),
        pytest.param(
            "GRAYSCALE",
            "0x59455247, 1, JPEG_ENCODE_IN_FORMAT_GRAY, JPEG_DOWN_SAMPLING_GRAY,",
            id="grayscale",
        ),
    ],
)
def test_pixel_format_constructor_arguments(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    pixel_format: str,
    expected: str,
) -> None:
    """Each pixel format passes its fourcc, bytes per pixel, JPEG input and sensor format."""
    config = tmp_path / "camera.yaml"
    config.write_text(CONFIG.format(pixel_format=pixel_format))
    main_cpp = generate_main(config)
    assert expected in main_cpp
    assert f"ESP_CAM_SENSOR_PIXFORMAT_{pixel_format})" in main_cpp

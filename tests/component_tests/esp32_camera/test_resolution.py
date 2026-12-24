"""Tests for the square and HVGA resolutions of esp32_camera."""

import pytest

from esphome import config_validation as cv
from esphome.components.esp32_camera import FRAME_SIZES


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
def test_resolution(resolution: str, size: str) -> None:
    key = cv.enum(FRAME_SIZES, upper=True)(resolution)
    assert str(FRAME_SIZES[key]) == f"esp32_camera::ESP32_CAMERA_SIZE_{size}"

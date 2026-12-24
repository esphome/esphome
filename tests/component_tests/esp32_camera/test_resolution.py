"""Tests for the square and HVGA resolutions of esp32_camera."""

import pytest

from esphome import config_validation as cv
from esphome.components.esp32_camera import (
    FRAME_SIZES,
    MIN_JPEG_BUFFER_SIZE,
    jpeg_buffer_floor,
)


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


@pytest.mark.parametrize(
    ("resolution", "floor"),
    [
        ("96x96", MIN_JPEG_BUFFER_SIZE),
        ("128x128", MIN_JPEG_BUFFER_SIZE),
        ("160x120", MIN_JPEG_BUFFER_SIZE),
        ("240x240", None),
        ("320x240", None),
        ("640x480", None),
    ],
)
def test_jpeg_buffer_floor(resolution: str, floor: int | None) -> None:
    assert jpeg_buffer_floor(cv.enum(FRAME_SIZES, upper=True)(resolution)) == floor

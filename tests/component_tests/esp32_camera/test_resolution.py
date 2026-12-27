"""Tests for the square and HVGA resolutions of esp32_camera."""

from pathlib import Path
import re

import pytest

from esphome import config_validation as cv
from esphome.components import esp32_camera
from esphome.components.esp32_camera import FRAME_SIZES
from esphome.components.esp32_camera.select import RESOLUTION_OPTIONS

COMPONENT_DIR = Path(esp32_camera.__file__).parent


def _driver_frame_sizes() -> dict[str, str]:
    """Map each ESP32CameraFrameSize name to its DRIVER_FRAME_SIZES entry."""
    header = (COMPONENT_DIR / "esp32_camera.h").read_text()
    enum_body = re.search(r"enum ESP32CameraFrameSize \{(.*?)\};", header, re.DOTALL)[1]
    names = re.findall(r"(ESP32_CAMERA_SIZE_\w+),", enum_body)
    source = (COMPONENT_DIR / "esp32_camera.cpp").read_text()
    table = re.search(r"DRIVER_FRAME_SIZES\[\] = \{(.*?)\};", source, re.DOTALL)[1]
    return dict(zip(names, re.findall(r"FRAMESIZE_\w+", table), strict=False))


@pytest.mark.parametrize(
    ("resolution", "size", "driver"),
    [
        ("96x96", "96X96", "FRAMESIZE_96X96"),
        ("128x128", "128X128", "FRAMESIZE_128X128"),
        ("240x240", "240X240", "FRAMESIZE_240X240"),
        ("320x320", "320X320", "FRAMESIZE_320X320"),
        ("480x320", "480X320", "FRAMESIZE_HVGA"),
        ("HVGA", "480X320", "FRAMESIZE_HVGA"),
    ],
)
def test_resolution(resolution: str, size: str, driver: str) -> None:
    key = cv.enum(FRAME_SIZES, upper=True)(resolution)
    name = f"ESP32_CAMERA_SIZE_{size}"
    assert str(FRAME_SIZES[key]) == f"esp32_camera::{name}"
    driver_sizes = _driver_frame_sizes()
    assert driver_sizes[name] == driver
    # The resolution select sends the option index as the enum value
    assert list(driver_sizes).index(name) == RESOLUTION_OPTIONS.index(size.lower())

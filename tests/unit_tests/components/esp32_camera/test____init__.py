"""Validate esp32_camera frame_buffer_location parsing."""

import pytest

from esphome import config_validation as cv
from esphome.components.esp32_camera import validate_fb_location_


@pytest.mark.parametrize("value", [0, None])
def test_non_string_location_raises_invalid(value: object) -> None:
    """A non-string location must raise a clean Invalid, not AttributeError."""
    with pytest.raises(cv.Invalid):
        validate_fb_location_(value)


@pytest.mark.parametrize("value", ["dram", "DRAM"])
def test_valid_locations(value: str) -> None:
    """Enum members pass validation."""
    assert validate_fb_location_(value) is not None

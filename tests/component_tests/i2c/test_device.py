"""Tests for the i2c device path validation."""

import pytest

from esphome import config_validation as cv
from esphome.components.i2c import validate_device


@pytest.mark.parametrize(
    "value",
    [
        "/dev/i2c-0",
        "/dev/bus/i2c/1",
    ],
)
def test_accepts_absolute_device_paths(value: str) -> None:
    assert validate_device(value) == value


@pytest.mark.parametrize(
    "value",
    [
        "i2c-0",
        "/dev/i2c-0/",
        "//dev/i2c-0",
        123,
        True,
        None,
    ],
)
def test_rejects_values_that_are_not_device_paths(value: object) -> None:
    with pytest.raises(cv.Invalid):
        validate_device(value)

"""Tests for the uart port validation."""

import pytest

from esphome import config_validation as cv
from esphome.components.uart import validate_port


@pytest.mark.parametrize(
    "value",
    [
        "/dev/ttyUSB0",
        "/dev/serial/by-id/usb-FTDI_FT232R_USB_IOU0-A1B2C3D4-if00-port0",
        "/dev/serial/by-path/pci-0000:00:14.0-usbv2-0:2:1.0-port0",
    ],
)
def test_accepts_absolute_device_paths(value: str) -> None:
    assert validate_port(value) == value


@pytest.mark.parametrize(
    "value",
    [
        "ttyUSB0",
        "/",
        "//dev/ttyUSB0",
        "/dev/ttyUSB0/",
        123,
        True,
    ],
)
def test_rejects_values_that_are_not_device_paths(value: object) -> None:
    with pytest.raises(cv.Invalid):
        validate_port(value)

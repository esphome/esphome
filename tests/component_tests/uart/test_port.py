"""Tests for the uart port path on the host platform."""

import pytest

from esphome import config_validation as cv
from esphome.components.uart import validate_port


@pytest.mark.parametrize(
    "port",
    [
        "/dev/ttyUSB0",
        "/dev/pts/0",
        "/dev/serial/by-id/usb-Silicon_Labs_CP2104-if00-port0",
        "/var/lib/gateway/ports/port1",
    ],
)
def test_valid_port_paths(port: str) -> None:
    assert validate_port(port) == port


@pytest.mark.parametrize(
    "port",
    ["ttyUSB0", "dev/ttyUSB0", "/ttyUSB0", "/dev/", "/dev//ttyUSB0", "COM3", ""],
)
def test_invalid_port_paths(port: str) -> None:
    with pytest.raises(cv.Invalid, match="valid device path"):
        validate_port(port)

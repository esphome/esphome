"""Tests for the Arduino framework version floor."""

import pytest

from esphome.components.esp8266 import (
    _arduino_check_versions,
    _format_framework_arduino_version,
    _framework_package_version,
)
import esphome.config_validation as cv
from esphome.const import CONF_PLATFORM_VERSION, CONF_VERSION
from esphome.core import EsphomeError


@pytest.mark.parametrize("version", ["2.7.4", "3.0.0", "3.0.2"])
def test_versions_before_3_1_are_rejected(version: str) -> None:
    with pytest.raises(cv.Invalid, match="requires Arduino core 3.1.0") as excinfo:
        _arduino_check_versions({CONF_VERSION: version})
    assert excinfo.value.path == [CONF_VERSION]


@pytest.mark.parametrize(
    ("version", "expected"),
    [
        ("3.1.0", "3.1.0"),
        ("3.1.2", "3.1.2"),
        ("recommended", "3.1.2"),
        ("latest", "3.1.2"),
    ],
)
def test_supported_versions_pass(version: str, expected: str) -> None:
    value = _arduino_check_versions({CONF_VERSION: version})
    assert value[CONF_VERSION] == expected
    assert value[CONF_PLATFORM_VERSION] == "platformio/espressif8266@4.2.1"


def test_custom_platform_version_kept() -> None:
    value = _arduino_check_versions(
        {CONF_VERSION: "3.1.0", CONF_PLATFORM_VERSION: "custom/platform"}
    )
    assert value[CONF_PLATFORM_VERSION] == "custom/platform"


def test_framework_package_version() -> None:
    assert _framework_package_version(cv.Version(3, 1, 2)) == "3.30102.0"
    assert _framework_package_version(cv.Version(3, 2, 0)) == "3.30200.0"
    # A future major bump needs its own encoding, not a doomed registry lookup
    with pytest.raises(EsphomeError, match="not supported yet"):
        _framework_package_version(cv.Version(4, 0, 0))
    # Cores before 3.x cannot build ESPHome (C++20) and are rejected
    with pytest.raises(EsphomeError, match="requires core 3"):
        _framework_package_version(cv.Version(2, 7, 4))


def test_format_framework_arduino_version_pins_all_series() -> None:
    """The PlatformIO source formatter across every encoding era."""

    assert _format_framework_arduino_version(cv.Version(3, 1, 2)) == "~3.30102.0"
    # Pre-3 cores are rejected with the version line anchored
    with pytest.raises(cv.Invalid, match="requires core 3"):
        _format_framework_arduino_version(cv.Version(2, 7, 4))
    # Anchored to the framework version line, not a bare EsphomeError
    with pytest.raises(cv.Invalid, match="not supported yet") as excinfo:
        _format_framework_arduino_version(cv.Version(4, 0, 0))
    assert excinfo.value.path == ["version"]

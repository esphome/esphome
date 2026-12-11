"""Tests for the espressif/w5500 driver version chosen per framework."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32.const import KEY_COMPONENTS, KEY_ESP32, KEY_REF
from esphome.core import CORE


@pytest.mark.parametrize(
    ("config", "expected"),
    [
        ("spi_own_bus.yaml", "2.0.1"),
        ("w5500_arduino.yaml", "1.0.1"),
        # arduino-esp32 added to an ESP-IDF build needs the older driver too
        ("w5500_idf_arduino_component.yaml", "1.0.1"),
        # A version the configuration gives for the driver is kept
        ("w5500_idf_pinned.yaml", "==1.0.0"),
    ],
)
def test_w5500_driver_version(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    expected: str,
) -> None:
    generate_main(component_config_path(config))

    assert CORE.data[KEY_ESP32][KEY_COMPONENTS]["espressif/w5500"][KEY_REF] == expected

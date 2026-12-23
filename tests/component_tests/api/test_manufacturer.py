"""Tests for the device manufacturer each platform sends through the API and MQTT."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE


@pytest.mark.parametrize(
    ("platform", "manufacturer"),
    [
        ("esp32", "Espressif"),
        ("esp8266", "Espressif"),
        ("rp2", "Raspberry Pi"),
        ("bk72xx", "Beken"),
        ("rtl87xx", "Realtek"),
        ("ln882x", "Lightning"),
        ("nrf52", "Nordic Semiconductor"),
        ("host", "Host"),
    ],
)
def test_platform_sets_manufacturer(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    platform: str,
    manufacturer: str,
) -> None:
    """Every platform sets the manufacturer once; the API and MQTT read it from the define."""
    generate_main(component_config_path(f"manufacturer_{platform}.yaml"))
    defines = {define.name: str(define.value) for define in CORE.defines}

    assert defines["ESPHOME_MANUFACTURER"] == f'"{manufacturer}"'

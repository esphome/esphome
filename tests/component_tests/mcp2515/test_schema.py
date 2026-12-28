"""MCP2515 configuration schema."""

from typing import Any

import pytest

from esphome.components.mcp2515 import canbus as mcp2515
import esphome.config_validation as cv
from esphome.const import PlatformFramework

from ..types import SetCoreConfigCallable

BASE_OPTIONS = {"can_id": 1, "cs_pin": 5}


def test_interrupt_pin_is_optional() -> None:
    """Without the INT output the controller is polled, as before."""
    assert "interrupt_pin" not in mcp2515.CONFIG_SCHEMA(BASE_OPTIONS)


def test_interrupt_pin_is_an_input() -> None:
    """The INT output is read as an internal input pin."""
    config = mcp2515.CONFIG_SCHEMA({**BASE_OPTIONS, "interrupt_pin": 4})
    assert config["interrupt_pin"]["number"] == 4
    assert config["interrupt_pin"]["mode"]["input"] is True


@pytest.mark.parametrize(
    ("platform", "pin", "message"),
    [
        pytest.param(
            PlatformFramework.ESP32_IDF,
            {"number": 4, "inverted": True},
            "active low",
            id="inverted",
        ),
        pytest.param(
            PlatformFramework.ESP8266_ARDUINO,
            {"number": 16, "inverted": False},
            "GPIO16",
            id="ESP8266 GPIO16",
        ),
    ],
)
def test_interrupt_pin_must_raise_falling_edge(
    set_core_config: SetCoreConfigCallable,
    platform: PlatformFramework,
    pin: dict[str, Any],
    message: str,
) -> None:
    """The driver wakes on the falling edge of the active-low INT output."""
    set_core_config(platform)
    with pytest.raises(cv.Invalid, match=message):
        mcp2515._interrupt_capable(pin)


def test_interrupt_pin_accepts_esp8266_interrupt_pin(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    pin = {"number": 5, "inverted": False}
    assert mcp2515._interrupt_capable(pin) == pin

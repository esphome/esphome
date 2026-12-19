"""The method neopixelbus picks when the config does not set one."""

from typing import Any

import pytest

from esphome.components.neopixelbus.const import CONF_BUS
from esphome.components.neopixelbus.light import _choose_default_method
from esphome.const import CONF_METHOD, CONF_PIN, CONF_TYPE


@pytest.mark.parametrize(
    ("config", "method_type", "bus"),
    [
        ({CONF_PIN: 3}, "esp8266_dma", None),
        ({CONF_PIN: 1}, "esp8266_uart", 0),
        ({CONF_PIN: 2}, "esp8266_uart", 1),
        ({CONF_PIN: 5}, "bit_bang", None),
        ({}, "spi", None),
    ],
)
def test_default_method(
    config: dict[str, Any], method_type: str, bus: int | None
) -> None:
    method = _choose_default_method(config)[CONF_METHOD]
    assert method[CONF_TYPE] == method_type
    assert method.get(CONF_BUS) == bus


def test_set_method_is_kept() -> None:
    config = {CONF_PIN: 3, CONF_METHOD: {CONF_TYPE: "bit_bang"}}
    assert _choose_default_method(config) is config

"""Tests for the request of UARTComponent::load_settings() on LibreTiny."""

import pytest

from esphome.components import uart
from esphome.const import PlatformFramework
from esphome.core import CORE
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("platform_framework", "defined"),
    [
        (PlatformFramework.BK72XX_ARDUINO, True),
        (PlatformFramework.LN882X_ARDUINO, True),
        (PlatformFramework.RTL87XX_ARDUINO, True),
        # These platforms define it in uart_component.h, or have no load_settings()
        (PlatformFramework.ESP32_IDF, False),
        (PlatformFramework.ESP8266_ARDUINO, False),
        (PlatformFramework.RP2040_ARDUINO, False),
    ],
)
def test_request_load_settings(
    set_core_config: SetCoreConfigCallable,
    platform_framework: PlatformFramework,
    defined: bool,
) -> None:
    set_core_config(platform_framework)

    uart.request_load_settings()

    assert ("USE_UART_LOAD_SETTINGS" in {d.name for d in CORE.defines}) is defined

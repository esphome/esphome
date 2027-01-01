"""Tests for hardware_uart_settings(), which other components call in final validation."""

import pytest

from esphome.components import uart
from esphome.config import Config
from esphome.const import (
    CONF_DEBUG,
    CONF_ID,
    CONF_RX_BUFFER_SIZE,
    CONF_TX_PIN,
    PlatformFramework,
)
from esphome.core import ID
from esphome.types import ConfigType
from tests.component_tests.helpers import uart_full_config
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("uart_conf", "expected"),
    [
        (
            {CONF_ID: ID("uart_0"), CONF_RX_BUFFER_SIZE: 256},
            uart.HardwareUARTSettings(
                rx_buffer_size=256, has_tx_pin=False, has_debug=False
            ),
        ),
        (
            {
                CONF_ID: ID("uart_0"),
                CONF_RX_BUFFER_SIZE: 2048,
                CONF_TX_PIN: {"number": 17},
                CONF_DEBUG: {},
            },
            uart.HardwareUARTSettings(
                rx_buffer_size=2048, has_tx_pin=True, has_debug=True
            ),
        ),
    ],
)
def test_returns_the_settings_of_the_uart(
    set_core_config: SetCoreConfigCallable,
    uart_conf: ConfigType,
    expected: uart.HardwareUARTSettings,
) -> None:
    other = {CONF_ID: ID("uart_1"), CONF_RX_BUFFER_SIZE: 512}
    set_core_config(
        PlatformFramework.ESP32_IDF, full_config=uart_full_config([other, uart_conf])
    )
    assert uart.hardware_uart_settings(ID("uart_0")) == expected


@pytest.mark.parametrize(
    "full_config",
    [
        # The id is declared elsewhere, such as a USB UART channel
        uart_full_config([{CONF_ID: ID("uart_1"), CONF_RX_BUFFER_SIZE: 256}]),
        # No uart: entry at all
        Config(),
    ],
)
def test_returns_none_for_an_id_not_under_uart(
    set_core_config: SetCoreConfigCallable, full_config: Config
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full_config)
    assert uart.hardware_uart_settings(ID("uart_0")) is None

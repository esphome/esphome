"""Tests that the emontx update platform keeps the UART interrupt running during flash writes."""

from collections.abc import Callable
from pathlib import Path

from esphome.components.esp32 import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE

UART_ISR_IN_IRAM = "CONFIG_UART_ISR_IN_IRAM"


def test_update_places_the_uart_isr_in_iram(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The download is staged in the flash while the hub still reads the emonTx."""
    generate_main(component_config_path("update.yaml"))

    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig[UART_ISR_IN_IRAM] is True
    # The handler calls the ISR functions of the ring buffer
    assert sdkconfig["CONFIG_RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH"] is False


def test_hub_alone_leaves_the_uart_isr_in_flash(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path("no_update.yaml"))

    assert UART_ISR_IN_IRAM not in CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]

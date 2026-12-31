"""Tests for which ESP8266 pin pairs enable the Arduino hardware Serial objects."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import final_validate as fv
from esphome.components.uart import esp8266_uses_software_serial
from esphome.config import Config
from esphome.const import CONF_BAUD_RATE, CONF_NUMBER, CONF_RX_PIN, CONF_TX_PIN
from esphome.core import CORE

CONFIG = """
esphome:
  name: test
esp8266:
  board: d1_mini
logger:
  baud_rate: 0
uart:
  baud_rate: 9600
{pins}
"""


@pytest.mark.parametrize(
    ("pins", "serial", "serial1"),
    [
        ("  tx_pin: GPIO1\n  rx_pin: GPIO3", True, False),
        ("  tx_pin: GPIO15\n  rx_pin: GPIO13", True, False),
        ("  rx_pin: GPIO13", True, False),
        ("  tx_pin: GPIO2", False, True),
        # Mixed UART0 pins: setup() picks software serial
        ("  tx_pin: GPIO1\n  rx_pin: GPIO13", False, False),
        ("  tx_pin: GPIO5\n  rx_pin: GPIO4", False, False),
    ],
)
def test_hardware_serial_defines_follow_setup_pin_pairs(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    pins: str,
    serial: bool,
    serial1: bool,
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(CONFIG.format(pins=pins), encoding="utf-8")
    generate_main(path)

    defines = {d.name for d in CORE.defines}
    assert ("USE_ESP8266_UART_SERIAL" in defines) is serial
    assert ("USE_ESP8266_UART_SERIAL1" in defines) is serial1


def _logger(hardware_uart: str, baud_rate: int = 115200) -> dict[str, dict]:
    return {"logger": {CONF_BAUD_RATE: baud_rate, "hardware_uart": hardware_uart}}


@pytest.mark.parametrize(
    ("tx", "rx", "full", "software"),
    [
        # Hardware pins, without a logger or with serial logging off
        (1, 3, {}, False),
        (1, None, {}, False),
        (None, 3, {}, False),
        (15, 13, {}, False),
        (None, 13, {}, False),
        (2, None, {}, False),
        (2, 8, {}, False),
        (15, 13, _logger("UART0", baud_rate=0), False),
        # Software pins, including pins mixed from two pairs
        (5, 4, {}, True),
        (1, 13, {}, True),
        (15, 3, {}, True),
        (2, 3, {}, True),
        # A logger on UART0 keeps the bus off its own UART0 pins only
        (1, 3, _logger("UART0"), False),
        (15, 13, _logger("UART0"), True),
        (2, None, _logger("UART0"), False),
        (5, 4, _logger("UART0"), True),
        (1, 3, _logger("UART0_SWAP"), True),
        (15, 13, _logger("UART0_SWAP"), False),
        (2, None, _logger("UART0_SWAP"), False),
        # A logger on UART1 leaves both UART0 pairs, and the bus still gets Serial1
        (1, 3, _logger("UART1"), False),
        (15, 13, _logger("UART1"), False),
        (2, None, _logger("UART1"), False),
        (5, 4, _logger("UART1"), True),
    ],
)
def test_esp8266_uses_software_serial_follows_the_port_choice_of_setup(
    tx: int | None, rx: int | None, full: dict[str, dict], software: bool
) -> None:
    bus = {
        pin: {CONF_NUMBER: num}
        for pin, num in ((CONF_TX_PIN, tx), (CONF_RX_PIN, rx))
        if num is not None
    }
    config = Config()
    config.update(full)
    token = fv.full_config.set(config)
    try:
        assert esp8266_uses_software_serial(bus) is software
    finally:
        fv.full_config.reset(token)

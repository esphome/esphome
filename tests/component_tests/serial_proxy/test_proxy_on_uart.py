"""Tests for finding the serial proxy configured on a UART."""

from pathlib import Path

import pytest

from esphome import config, yaml_util
from esphome.components import serial_proxy
from esphome.const import CONF_ID, CONF_UART_ID
from esphome.core import CORE, ID


def _proxy(proxy_id: str, uart_id: str) -> dict:
    return {CONF_ID: ID(proxy_id), CONF_UART_ID: ID(uart_id)}


@pytest.mark.parametrize(
    ("full_config", "expected"),
    [
        ({"serial_proxy": [_proxy("p0", "u0"), _proxy("p1", "u1")]}, ID("p1")),
        ({"serial_proxy": [_proxy("p1", "u2")]}, None),
        ({}, None),
    ],
    ids=["proxy_on_that_uart", "proxy_on_another_uart", "no_proxy"],
)
def test_proxy_on_uart(full_config: dict, expected: ID | None) -> None:
    assert serial_proxy.proxy_on_uart(ID("u1"), full_config) == expected


TWO_PROXIES_ON_ONE_UART = """
esphome:
  name: two-proxies
esp32:
  board: esp32dev
  framework:
    type: esp-idf
wifi:
  ssid: x
  password: password1
api:
uart:
  - id: uart_bus
    rx_pin: GPIO16
    tx_pin: GPIO17
    baud_rate: 115200
serial_proxy:
  - id: p1
    name: First
    port_type: TTL
    uart_id: uart_bus
  - id: p2
    name: Second
    port_type: TTL
    uart_id: uart_bus
"""


@pytest.mark.parametrize(
    ("testing_mode", "refused"),
    [(False, True), (True, False)],
    ids=["normal_build", "grouped_test_build"],
)
def test_config_with_two_proxies_on_one_uart(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    testing_mode: bool,
    refused: bool,
) -> None:
    path = tmp_path / "two_proxies.yaml"
    path.write_text(TWO_PROXIES_ON_ONE_UART, encoding="utf-8")
    CORE.config_path = path
    monkeypatch.setattr(CORE, "testing_mode", testing_mode)
    result = config.validate_config(yaml_util.load_yaml(path), {})
    assert (
        any(
            "uart_id uart_bus is used by more than one serial_proxy" in str(err)
            for err in result.errors
        )
        is refused
    ), result.errors

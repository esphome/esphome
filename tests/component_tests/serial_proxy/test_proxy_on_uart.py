"""Tests for finding the serial proxy configured on a UART."""

import pytest

from esphome.components import serial_proxy
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_UART_ID
from esphome.core import ID


def _proxy(proxy_id: str, uart_id: str) -> dict:
    return {CONF_ID: ID(proxy_id), CONF_UART_ID: ID(uart_id)}


def test_returns_the_proxy_on_that_uart() -> None:
    config = {"serial_proxy": [_proxy("p0", "u0"), _proxy("p1", "u1")]}
    assert serial_proxy.proxy_on_uart(ID("u1"), config) == ID("p1")


def test_returns_none_without_a_proxy_on_that_uart() -> None:
    assert (
        serial_proxy.proxy_on_uart(ID("u1"), {"serial_proxy": [_proxy("p1", "u2")]})
        is None
    )
    assert serial_proxy.proxy_on_uart(ID("u1"), {}) is None


def test_two_proxies_on_one_uart_are_refused() -> None:
    config = {"serial_proxy": [_proxy("p1", "u1"), _proxy("p2", "u1")]}
    with pytest.raises(cv.Invalid):
        serial_proxy.proxy_on_uart(ID("u1"), config)

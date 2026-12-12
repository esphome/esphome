"""Tests for marking UARTs that serve several clients at once."""

from esphome.components import tcp_uart, uart
from esphome.const import CONF_ID
from esphome.core import ID


def test_only_a_marked_uart_is_multi_client() -> None:
    uart.mark_multi_client(ID("server", is_declaration=True))
    assert uart.is_multi_client(ID("server"))
    assert not uart.is_multi_client(ID("bus"))


def test_tcp_uart_with_two_connections_is_multi_client() -> None:
    tcp_uart.CONFIG_SCHEMA(
        {CONF_ID: "link", "role": "server", "port": 6638, "max_connections": 2}
    )
    assert uart.is_multi_client(ID("link"))

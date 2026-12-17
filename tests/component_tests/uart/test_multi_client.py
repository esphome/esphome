"""Tests for marking UARTs that serve several clients at once."""

from esphome.components import uart
from esphome.core import ID


def test_only_a_marked_uart_is_multi_client() -> None:
    uart.mark_multi_client(ID("server", is_declaration=True))
    assert uart.is_multi_client(ID("server"))
    assert not uart.is_multi_client(ID("bus"))

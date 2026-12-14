"""Tests for the tcp_uart configuration."""

import pytest

from esphome.components import tcp_uart, uart
from esphome.components.const import CONF_HOST
from esphome.const import CONF_ID, CONF_MAX_CONNECTIONS, CONF_PORT
from esphome.core import ID
from esphome.types import ConfigType


@pytest.mark.parametrize(
    ("conf", "multi_client"),
    [
        ({"role": "client", CONF_HOST: "192.168.1.10"}, False),
        ({"role": "server"}, False),
        ({"role": "server", CONF_MAX_CONNECTIONS: 1}, False),
        ({"role": "server", CONF_MAX_CONNECTIONS: 2}, True),
    ],
    ids=["client", "server_default", "one_connection", "two_connections"],
)
def test_marks_a_server_with_several_connections_as_multi_client(
    conf: ConfigType, multi_client: bool
) -> None:
    tcp_uart.CONFIG_SCHEMA({CONF_ID: "tcp_line", CONF_PORT: 6638, **conf})
    assert uart.is_multi_client(ID("tcp_line")) is multi_client

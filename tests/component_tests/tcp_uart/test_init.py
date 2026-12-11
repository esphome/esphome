"""Tests for the tcp_uart configuration."""

import pytest

from esphome.components import tcp_uart, uart
from esphome.const import CONF_ID, CONF_MAX_CONNECTIONS, PlatformFramework
from esphome.core import ID
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("conf", "multi_client"),
    [
        ({}, False),
        ({CONF_MAX_CONNECTIONS: 1}, False),
        ({CONF_MAX_CONNECTIONS: 2}, True),
    ],
    ids=["client", "one_connection", "two_connections"],
)
def test_marks_a_server_with_several_connections_as_multi_client(
    set_core_config: SetCoreConfigCallable, conf: ConfigType, multi_client: bool
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    tcp_uart._mark_multi_client({CONF_ID: ID("tcp_line"), **conf})
    assert uart.is_multi_client(ID("tcp_line")) is multi_client

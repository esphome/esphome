"""Tests for socket.fast_select_enabled(), which other components ask in final validation."""

import pytest

from esphome.components import socket
from esphome.const import PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("platform_framework", "implementation", "expected"),
    [
        (PlatformFramework.ESP32_IDF, socket.IMPLEMENTATION_BSD_SOCKETS, True),
        (PlatformFramework.ESP32_IDF, socket.IMPLEMENTATION_LWIP_SOCKETS, True),
        (PlatformFramework.ESP32_IDF, socket.IMPLEMENTATION_LWIP_TCP, False),
        (PlatformFramework.BK72XX_ARDUINO, socket.IMPLEMENTATION_LWIP_SOCKETS, True),
        (PlatformFramework.ESP8266_ARDUINO, socket.IMPLEMENTATION_LWIP_TCP, False),
        (PlatformFramework.HOST_NATIVE, socket.IMPLEMENTATION_BSD_SOCKETS, False),
    ],
)
def test_fast_select_enabled(
    set_core_config: SetCoreConfigCallable,
    platform_framework: PlatformFramework,
    implementation: str,
    expected: bool,
) -> None:
    set_core_config(
        platform_framework,
        full_config={socket.DOMAIN: {socket.CONF_IMPLEMENTATION: implementation}},
    )
    assert socket.fast_select_enabled() is expected


def test_fast_select_disabled_without_socket(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Without the socket component its to_code never adds the fast select flag."""
    set_core_config(PlatformFramework.ESP32_IDF, full_config={})
    assert socket.fast_select_enabled() is False

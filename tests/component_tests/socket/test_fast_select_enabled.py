"""Tests for socket.fast_select_enabled(), which other components ask in final validation and code generation."""

import pytest

from esphome.components import socket
from esphome.components.esp32 import KEY_VARIANT
from esphome.components.esp32.const import VARIANT_ESP32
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
        # None: the platform's default implementation, as when socket is auto-loaded
        (PlatformFramework.ESP32_IDF, None, True),
        (PlatformFramework.ESP8266_ARDUINO, None, False),
    ],
)
def test_fast_select_enabled(
    set_core_config: SetCoreConfigCallable,
    platform_framework: PlatformFramework,
    implementation: str | None,
    expected: bool,
) -> None:
    # The schema's ESP32 default reads the variant
    platform_data = (
        {KEY_VARIANT: VARIANT_ESP32}
        if platform_framework == PlatformFramework.ESP32_IDF
        else None
    )
    set_core_config(platform_framework, platform_data=platform_data)
    socket.CONFIG_SCHEMA(
        {} if implementation is None else {socket.CONF_IMPLEMENTATION: implementation}
    )
    assert socket.fast_select_enabled() is expected


def test_fast_select_disabled_without_socket(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Without the socket component its to_code never adds the fast select flag."""
    set_core_config(PlatformFramework.ESP32_IDF)
    assert socket.fast_select_enabled() is False

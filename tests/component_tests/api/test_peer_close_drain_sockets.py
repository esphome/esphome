"""Tests for the socket budget of the API's peer-close drain."""

from unittest.mock import patch

import pytest

from esphome.components.api import CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA
from esphome.components.esp32 import KEY_BOARD, KEY_VARIANT, VARIANT_ESP32
from esphome.const import PlatformFramework
from esphome.core import CORE
import esphome.final_validate as fv
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("platform", "fast_select", "core_locking", "expected"),
    [
        (PlatformFramework.ESP32_IDF, True, True, 2),
        (PlatformFramework.ESP32_IDF, False, True, None),
        (PlatformFramework.ESP32_IDF, True, False, None),
        (PlatformFramework.ESP8266_ARDUINO, True, True, None),
    ],
)
def test_drain_sockets_budgeted_only_where_compiled_in(
    set_core_config: SetCoreConfigCallable,
    platform: PlatformFramework,
    fast_select: bool,
    core_locking: bool,
    expected: int | None,
) -> None:
    """The two drain sockets count only where USE_API_PEER_CLOSE_DRAIN is defined."""
    platform_data = (
        {KEY_BOARD: "esp32dev", KEY_VARIANT: VARIANT_ESP32}
        if platform == PlatformFramework.ESP32_IDF
        else {}
    )
    set_core_config(platform, platform_data=platform_data)
    config = CONFIG_SCHEMA({})
    token = fv.full_config.set({"api": config})
    try:
        with (
            patch(
                "esphome.components.socket.fast_select_enabled",
                return_value=fast_select,
            ),
            patch(
                "esphome.components.esp32.lwip_tcpip_core_locking_enabled",
                return_value=core_locking,
            ),
        ):
            FINAL_VALIDATE_SCHEMA(config)
    finally:
        fv.full_config.reset(token)
    assert (
        CORE.data.get("socket_consumers_tcp", {}).get("api_peer_close_drain")
        == expected
    )

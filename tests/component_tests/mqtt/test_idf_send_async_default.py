"""Tests for the idf_send_async default change warning."""

from __future__ import annotations

import logging

import pytest

from esphome.components.esp32 import KEY_VARIANT
from esphome.components.esp32.const import VARIANT_ESP32
from esphome.components.mqtt import CONF_IDF_SEND_ASYNC, CONFIG_SCHEMA
from esphome.const import CONF_BROKER, PlatformFramework

from ..types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("platform", "extra", "warns"),
    [
        (PlatformFramework.ESP32_IDF, {}, True),
        (PlatformFramework.ESP32_IDF, {CONF_IDF_SEND_ASYNC: False}, False),
        (PlatformFramework.ESP32_IDF, {CONF_IDF_SEND_ASYNC: True}, False),
        (PlatformFramework.ESP8266_ARDUINO, {}, False),
    ],
)
def test_idf_send_async_default_warning(
    set_core_config: SetCoreConfigCallable,
    caplog: pytest.LogCaptureFixture,
    platform: PlatformFramework,
    extra: dict[str, bool],
    warns: bool,
) -> None:
    """Only an ESP32 config that leaves idf_send_async unset is warned."""
    set_core_config(platform, platform_data={KEY_VARIANT: VARIANT_ESP32})
    with caplog.at_level(logging.WARNING):
        config = CONFIG_SCHEMA({CONF_BROKER: "192.168.1.2", **extra})
    assert ("2027.6.0" in caplog.text) is warns
    assert config.get(CONF_IDF_SEND_ASYNC) == extra.get(CONF_IDF_SEND_ASYNC)

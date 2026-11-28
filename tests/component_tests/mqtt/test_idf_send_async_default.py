"""Tests for the idf_send_async default change warning."""

from __future__ import annotations

import logging

import pytest

from esphome.components.mqtt import CONF_IDF_SEND_ASYNC, _warn_idf_send_async_default
from esphome.const import PlatformFramework

from ..types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("platform", "config", "warns"),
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
    config: dict[str, bool],
    warns: bool,
) -> None:
    """Only an ESP32 config that leaves idf_send_async unset is warned."""
    set_core_config(platform)
    with caplog.at_level(logging.WARNING):
        assert _warn_idf_send_async_default(config) == config
    assert ("2027.6.0" in caplog.text) is warns

"""Tests for http_request_settings(), which other components call in final validation."""

import pytest

from esphome.components import http_request
from esphome.components.http_request import (
    CONF_BUFFER_SIZE_TX,
    CONF_FOLLOW_REDIRECTS,
    CONF_REDIRECT_LIMIT,
)
from esphome.config import Config
from esphome.const import PlatformFramework
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("platform_framework", "conf", "expected"),
    [
        (
            PlatformFramework.ESP32_IDF,
            {
                CONF_BUFFER_SIZE_TX: 2048,
                CONF_FOLLOW_REDIRECTS: True,
                CONF_REDIRECT_LIMIT: 3,
            },
            http_request.HttpRequestSettings(
                buffer_size_tx=2048, follow_redirects=True, redirect_limit=3
            ),
        ),
        # buffer_size_tx is an ESP32 option
        (
            PlatformFramework.ESP8266_ARDUINO,
            {CONF_FOLLOW_REDIRECTS: False, CONF_REDIRECT_LIMIT: 1},
            http_request.HttpRequestSettings(
                buffer_size_tx=None, follow_redirects=False, redirect_limit=1
            ),
        ),
    ],
)
def test_returns_the_settings(
    set_core_config: SetCoreConfigCallable,
    platform_framework: PlatformFramework,
    conf: ConfigType,
    expected: http_request.HttpRequestSettings,
) -> None:
    full = Config()
    full[http_request.DOMAIN] = conf
    set_core_config(platform_framework, full_config=full)
    assert http_request.http_request_settings() == expected


def test_returns_none_without_http_request(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=Config())
    assert http_request.http_request_settings() is None

"""Tests for the mqtt publish_queue_size option."""

import pytest

from esphome import config_validation as cv
from esphome.components.esp32.const import KEY_VARIANT, VARIANT_ESP32S3
from esphome.components.mqtt import (
    CONF_IDF_SEND_ASYNC,
    CONF_PUBLISH_QUEUE_SIZE,
    CONFIG_SCHEMA,
    validate_config,
)
from esphome.const import CONF_BROKER, CONF_TOPIC_PREFIX, PlatformFramework

from ..types import SetCoreConfigCallable


@pytest.mark.parametrize("value", [8, 128, 255])
def test_range_accepted(set_core_config: SetCoreConfigCallable, value: int) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32S3}
    )
    config = CONFIG_SCHEMA(
        {
            CONF_BROKER: "192.168.1.2",
            CONF_IDF_SEND_ASYNC: True,
            CONF_PUBLISH_QUEUE_SIZE: value,
        }
    )
    assert config[CONF_PUBLISH_QUEUE_SIZE] == value


@pytest.mark.parametrize("value", [0, 7, 256])
def test_out_of_range_rejected(
    set_core_config: SetCoreConfigCallable, value: int
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32S3}
    )
    with pytest.raises(cv.Invalid, match=CONF_PUBLISH_QUEUE_SIZE):
        CONFIG_SCHEMA(
            {
                CONF_BROKER: "192.168.1.2",
                CONF_IDF_SEND_ASYNC: True,
                CONF_PUBLISH_QUEUE_SIZE: value,
            }
        )


def test_rejected_on_esp8266(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    with pytest.raises(cv.Invalid, match="ESP32"):
        CONFIG_SCHEMA({CONF_BROKER: "192.168.1.2", CONF_PUBLISH_QUEUE_SIZE: 64})


def test_rejected_without_send_async() -> None:
    with pytest.raises(cv.Invalid, match="requires 'idf_send_async: true'"):
        validate_config(
            {
                CONF_TOPIC_PREFIX: "node",
                CONF_IDF_SEND_ASYNC: False,
                CONF_PUBLISH_QUEUE_SIZE: 64,
            }
        )

"""Tests for the mqtt publish_queue_size option."""

from collections.abc import Callable
from pathlib import Path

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
from esphome.core import CORE

from ..types import SetCoreConfigCallable


@pytest.fixture
def esp32_idf(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32S3}
    )


def _async_config(value: int) -> dict:
    return {
        CONF_BROKER: "192.168.1.2",
        CONF_IDF_SEND_ASYNC: True,
        CONF_PUBLISH_QUEUE_SIZE: value,
    }


@pytest.mark.usefixtures("esp32_idf")
@pytest.mark.parametrize("value", [8, 254])
def test_range_limits_accepted(value: int) -> None:
    assert CONFIG_SCHEMA(_async_config(value))[CONF_PUBLISH_QUEUE_SIZE] == value


@pytest.mark.usefixtures("esp32_idf")
@pytest.mark.parametrize("value", [7, 255])
def test_out_of_range_rejected(value: int) -> None:
    with pytest.raises(cv.Invalid, match=CONF_PUBLISH_QUEUE_SIZE):
        CONFIG_SCHEMA(_async_config(value))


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


CONFIG = """\
esphome:
  name: test

esp32:
  board: esp32dev
  framework:
    type: esp-idf

wifi:
  ssid: test
  password: testtest

mqtt:
  broker: 192.168.1.2
  idf_send_async: true
{queue}"""


@pytest.mark.parametrize(
    ("queue", "expected"), [("  publish_queue_size: 128\n", 128), ("", 29)]
)
def test_define(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    queue: str,
    expected: int,
) -> None:
    """The size reaches the C++ define and the buffer, two words a slot; without the option it is the default."""
    path = tmp_path / "test.yaml"
    path.write_text(CONFIG.format(queue=queue))
    main_cpp = generate_main(path)
    defines = {d.name: str(d.value) for d in CORE.defines}
    assert defines.get("MQTT_PUBLISH_QUEUE_SIZE") == str(expected)
    assert (
        f"set_publish_queue_buffer(esphome::word_only_alloc<uint32_t>({expected * 2}))"
        in main_cpp
    )
    assert "USE_MQTT_IDF_ENQUEUE" in defines


def test_buffer_in_psram(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    """With PSRAM the ring goes there."""
    path = tmp_path / "test.yaml"
    path.write_text(CONFIG.format(queue="\npsram:\n"))
    assert "set_publish_queue_buffer(psram_buffer<uint32_t>(58))" in generate_main(path)

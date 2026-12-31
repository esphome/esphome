"""Regression tests for the Zigbee light hooks."""

from collections.abc import Callable
from unittest.mock import Mock

import pytest

from esphome.components import zigbee
from esphome.components.light import LightOutput, LightType, light_schema
from esphome.components.zigbee import zigbee_esp32
from esphome.components.zigbee.const import (
    CONF_ENDPOINT,
    CONF_USE_DEVICE_TYPE,
    CONF_ZIGBEE_LIGHT,
)
from esphome.components.zigbee.const_esp32 import KEY_ZIGBEE_EP
import esphome.config_validation as cv
from esphome.const import CONF_INTERNAL, PlatformFramework
from esphome.core import CORE
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


@pytest.fixture(name="configured_light")
def configured_light_fixture(
    set_core_config: SetCoreConfigCallable,
) -> Callable[..., ConfigType]:
    """Build a real light schema config in an ESP32 + Zigbee context."""
    set_core_config(PlatformFramework.ESP32_IDF)
    CORE.loaded_integrations.update({"esp32", "zigbee"})

    def make_light(**extra: object) -> ConfigType:
        return light_schema(LightOutput, LightType.BINARY)(
            {"name": "Test light", **extra}
        )

    return make_light


def test_light_schema_accepts_ordinary_light(
    configured_light: Callable[..., ConfigType],
) -> None:
    assert configured_light()["name"] == "Test light"


def test_light_schema_skips_zigbee_validation_for_internal_light(
    configured_light: Callable[..., ConfigType],
) -> None:
    config = configured_light(**{CONF_INTERNAL: True, "report": "enable"})

    assert config["report"] == "enable"


def test_light_schema_accepts_light_without_zigbee(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)

    assert (
        light_schema(LightOutput, LightType.BINARY)({"name": "Test light"})["name"]
        == "Test light"
    )


def test_validate_light_skips_validation_when_zigbee_is_not_loaded() -> None:
    config: ConfigType = {"report": "enable"}

    assert zigbee.validate_light(config) is config


def test_validate_light_device_type_defaults_true() -> None:
    config: ConfigType = {}

    zigbee_esp32.validate_light_esp32(config)

    assert config[CONF_USE_DEVICE_TYPE] is True


def test_validate_light_device_type_cannot_be_disabled() -> None:
    with pytest.raises(cv.Invalid, match="cannot be set to false"):
        zigbee_esp32.validate_light_esp32({CONF_USE_DEVICE_TYPE: False})


def test_validate_light_registers_endpoint_and_forwards_endpoint(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    add_ep = Mock()
    monkeypatch.setattr(zigbee_esp32, "add_ep", add_ep)
    config: ConfigType = {CONF_ENDPOINT: 3}

    zigbee_esp32.validate_light_esp32(config)

    assert KEY_ZIGBEE_EP in config
    assert CONF_ZIGBEE_LIGHT in config
    assert add_ep.call_args.args[1] == 3

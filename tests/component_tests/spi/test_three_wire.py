"""Tests for devices that answer on the MOSI line."""

from unittest.mock import AsyncMock

import pytest

from esphome import config_validation as cv
import esphome.codegen as cg
from esphome.components.sn74hc595 import CONF_SN74HC595
from esphome.components.spi import (
    CONF_INTERFACE_INDEX,
    final_validate_device_schema,
    register_spi_device,
)
from esphome.config import Config
from esphome.const import (
    CONF_ID,
    CONF_MISO_PIN,
    CONF_MOSI_PIN,
    CONF_NUMBER,
    CONF_SPI_ID,
    PlatformFramework,
)
from esphome.core import CORE, ID
import esphome.final_validate as fv
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


def _validate(bus: ConfigType) -> None:
    bus_id = ID("bus", is_declaration=True)
    full_config = Config()
    full_config["spi"] = [{CONF_ID: bus_id, **bus}]
    full_config.declare_ids.append((bus_id, ["spi", 0, CONF_ID]))
    token = fv.full_config.set(full_config)
    try:
        final_validate_device_schema(
            "radio", require_mosi=False, require_miso=False, three_wire=True
        )({CONF_SPI_ID: ID("bus", is_declaration=False)})
    finally:
        fv.full_config.reset(token)


def _mosi_pin() -> ConfigType:
    return {CONF_MOSI_PIN: {CORE.target_platform: None, CONF_NUMBER: 23}}


PLATFORMS = pytest.mark.parametrize(
    "platform_framework",
    [
        PlatformFramework.ESP32_IDF,
        PlatformFramework.ESP8266_ARDUINO,
        PlatformFramework.RP2_ARDUINO,
        PlatformFramework.NRF52_ZEPHYR,
    ],
)


@PLATFORMS
def test_accepts_a_software_bus(
    set_core_config: SetCoreConfigCallable, platform_framework: PlatformFramework
) -> None:
    set_core_config(platform_framework)
    _validate(_mosi_pin())


@PLATFORMS
def test_refuses_a_hardware_bus(
    set_core_config: SetCoreConfigCallable, platform_framework: PlatformFramework
) -> None:
    set_core_config(platform_framework)
    with pytest.raises(cv.Invalid, match="interface: software"):
        _validate({**_mosi_pin(), CONF_INTERFACE_INDEX: 0})


def test_needs_the_mosi_pin(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(cv.Invalid, match="mosi_pin"):
        _validate({CONF_MISO_PIN: 19})


def test_refuses_a_pin_of_an_expander(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(cv.Invalid, match="pin of the chip itself"):
        _validate({CONF_MOSI_PIN: {CONF_SN74HC595: "expander", CONF_NUMBER: 3}})


@pytest.mark.asyncio
async def test_generated_code(monkeypatch: pytest.MonkeyPatch) -> None:
    calls = []
    monkeypatch.setattr(cg, "add", lambda expression: calls.append(str(expression)))
    monkeypatch.setattr(cg, "add_variable", AsyncMock())
    monkeypatch.setattr(cg, "add_pin", AsyncMock())
    await register_spi_device(
        cg.MockObj("radio", "->"), {CONF_SPI_ID: ID("bus")}, three_wire=True
    )
    assert calls == ["radio->set_three_wire(true)"]
    assert "USE_SPI_THREE_WIRE" in {define.name for define in CORE.defines}

"""Tests for devices that answer on the MOSI line."""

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
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable

CHIP_PIN = {CONF_NUMBER: 23}
EXPANDER_PIN = {CONF_SN74HC595: ID("expander"), CONF_NUMBER: 3}


def _validate(
    set_core_config: SetCoreConfigCallable, bus: ConfigType, **options: bool
) -> None:
    full = Config()
    full["spi"] = [{CONF_ID: ID("bus"), **bus}]
    full.declare_ids.append((ID("bus"), ["spi", 0, CONF_ID]))
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full)
    final_validate_device_schema(
        "radio", require_mosi=False, require_miso=False, **options
    )({CONF_SPI_ID: ID("bus")})


@pytest.mark.parametrize(
    ("bus", "options"),
    [
        pytest.param({CONF_MOSI_PIN: CHIP_PIN}, {"three_wire": True}, id="three_wire"),
        pytest.param(
            {CONF_MOSI_PIN: EXPANDER_PIN, CONF_INTERFACE_INDEX: 0}, {}, id="other"
        ),
    ],
)
def test_accepts_a_bus(
    set_core_config: SetCoreConfigCallable, bus: ConfigType, options: dict[str, bool]
) -> None:
    _validate(set_core_config, bus, **options)


@pytest.mark.parametrize(
    ("bus", "message"),
    [
        ({CONF_MOSI_PIN: CHIP_PIN, CONF_INTERFACE_INDEX: 0}, "interface: software"),
        ({CONF_MISO_PIN: CHIP_PIN}, "declare a mosi_pin"),
        ({CONF_MOSI_PIN: EXPANDER_PIN}, "I/O expander"),
    ],
)
def test_refuses_a_bus_that_cannot_read(
    set_core_config: SetCoreConfigCallable, bus: ConfigType, message: str
) -> None:
    with pytest.raises(cv.Invalid, match=message):
        _validate(set_core_config, bus, three_wire=True)


@pytest.mark.parametrize(
    ("options", "adds_the_code"),
    [
        pytest.param({}, False, id="other"),
        pytest.param({"three_wire": True}, True, id="three_wire"),
    ],
)
def test_only_a_three_wire_device_adds_the_code(
    options: dict[str, bool], adds_the_code: bool
) -> None:
    CORE.register_variable(ID("bus"), cg.MockObj("bus"))

    async def register() -> None:
        await register_spi_device(
            cg.MockObj("radio", "->"), {CONF_SPI_ID: ID("bus")}, **options
        )

    CORE.add_job(register)
    CORE.flush_tasks()
    assert ("radio->set_three_wire(true);" in CORE.cpp_main_section) is adds_the_code
    defines = {define.name for define in CORE.defines}
    assert ("USE_SPI_THREE_WIRE" in defines) is adds_the_code

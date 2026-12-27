"""Tests for checking devices on a bus that runs with the settings of the bus behind it."""

import pytest

from esphome import config_validation as cv
from esphome.components import i2c
from esphome.config import Config
from esphome.const import (
    CONF_CHANNELS,
    CONF_FREQUENCY,
    CONF_I2C_ID,
    CONF_ID,
    CONF_TIMEOUT,
    PlatformFramework,
)
from esphome.core import ID
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


def _set_up_buses(
    set_core_config: SetCoreConfigCallable,
    *,
    bus: ConfigType | None = None,
    mux: ConfigType | None = None,
    port: ConfigType | None = None,
) -> None:
    """A bus, a multiplexer on it and one port, as the schemas and the ID pass leave them."""
    full = Config()
    full["i2c"] = [{CONF_ID: ID("pins"), **(bus or {})}]
    full["mux"] = [
        {CONF_ID: ID("mux0"), CONF_CHANNELS: [{CONF_ID: ID("port0"), **(port or {})}]}
        | (mux or {})
    ]
    full.declare_ids.append((ID("pins"), ["i2c", 0, CONF_ID]))
    full.declare_ids.append((ID("mux0"), ["mux", 0, CONF_ID]))
    full.declare_ids.append((ID("port0"), ["mux", 0, CONF_CHANNELS, 0, CONF_ID]))
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full)
    i2c.inherit_settings(ID("port0"), ID("mux0"))
    i2c.inherit_settings(ID("mux0"), ID("pins"))


def _check_device(bus_id: str = "port0", **limits: str) -> None:
    i2c.final_validate_device_schema("test_device", **limits)({CONF_I2C_ID: ID(bus_id)})


@pytest.mark.parametrize(
    ("bus", "mux", "port", "owner"),
    [
        pytest.param(400e3, None, None, ["i2c", 0], id="bus"),
        pytest.param(100e3, 400e3, None, ["mux", 0], id="multiplexer"),
        pytest.param(100e3, 100e3, 400e3, ["mux", 0, CONF_CHANNELS, 0], id="port"),
    ],
)
def test_the_nearest_frequency_is_checked(
    set_core_config: SetCoreConfigCallable,
    bus: float,
    mux: float | None,
    port: float | None,
    owner: list[str | int],
) -> None:
    _set_up_buses(
        set_core_config,
        bus={CONF_FREQUENCY: bus},
        mux={CONF_FREQUENCY: mux} if mux else None,
        port={CONF_FREQUENCY: port} if port else None,
    )
    _check_device(min_frequency="400kHz", max_frequency="400kHz")
    with pytest.raises(cv.Invalid, match="frequency of over 100kHz") as err:
        _check_device(max_frequency="100kHz")
    assert err.value.path[-len(owner) - 1 :] == [*owner, CONF_FREQUENCY]


def test_each_setting_is_looked_up_on_its_own(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_up_buses(
        set_core_config,
        bus={CONF_FREQUENCY: 400e3, CONF_TIMEOUT: cv.time_period("10ms")},
        port={CONF_FREQUENCY: 50e3},
    )
    _check_device(max_frequency="100kHz", min_timeout="10ms")
    with pytest.raises(cv.Invalid, match="minimum timeout of 20ms"):
        _check_device(max_frequency="100kHz", min_timeout="20ms")


def test_a_setting_nothing_provides_is_still_required(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_up_buses(set_core_config, bus={CONF_FREQUENCY: 50e3})
    with pytest.raises(cv.Invalid, match="required key not provided"):
        _check_device(min_timeout="10ms")


def test_device_directly_on_the_bus(set_core_config: SetCoreConfigCallable) -> None:
    _set_up_buses(set_core_config, bus={CONF_FREQUENCY: 400e3})
    _check_device("pins", max_frequency="400kHz")
    with pytest.raises(cv.Invalid, match="frequency of over 100kHz"):
        _check_device("pins", max_frequency="100kHz")


def test_lookup_ends_on_a_loop(set_core_config: SetCoreConfigCallable) -> None:
    _set_up_buses(set_core_config)
    i2c.inherit_settings(ID("pins"), ID("port0"))
    with pytest.raises(cv.Invalid, match="required key not provided"):
        _check_device(max_frequency="400kHz")

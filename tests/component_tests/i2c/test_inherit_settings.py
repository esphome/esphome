"""Tests for checking devices on a multiplexer port against the settings the port runs with."""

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

PATHS = {
    "pins": ["i2c", 0],
    "outer_mux": ["mux", 0],
    "outer_port": ["mux", 0, CONF_CHANNELS, 0],
    "inner_mux": ["mux", 1],
    "inner_port": ["mux", 1, CONF_CHANNELS, 0],
}


def _set_up_buses(
    set_core_config: SetCoreConfigCallable, settings: dict[str, ConfigType]
) -> None:
    """A bus with a multiplexer, and a second one behind its port, as the schemas and the ID pass leave them."""

    def entry(name: str, **extra: list[ConfigType]) -> ConfigType:
        return {CONF_ID: ID(name), **settings.get(name, {}), **extra}

    full = Config()
    full["i2c"] = [entry("pins")]
    full["mux"] = [
        entry(f"{mux}_mux", **{CONF_CHANNELS: [entry(f"{mux}_port")]})
        for mux in ("outer", "inner")
    ]
    for name, path in PATHS.items():
        full.declare_ids.append((ID(name), [*path, CONF_ID]))
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full)
    i2c.inherit_settings(ID("inner_port"), ID("inner_mux"), ID("outer_port"))
    i2c.inherit_settings(ID("outer_port"), ID("outer_mux"), ID("pins"))


def _check_device(bus_id: str, **limits: str) -> None:
    i2c.final_validate_device_schema("test_device", **limits)({CONF_I2C_ID: ID(bus_id)})


@pytest.mark.parametrize(
    ("bus_id", "set_on", "owner"),
    [
        ("pins", ["pins"], "pins"),
        ("outer_port", ["pins"], "pins"),
        ("outer_port", ["pins", "outer_mux"], "outer_mux"),
        ("outer_port", ["pins", "outer_mux", "outer_port"], "outer_port"),
        ("outer_port", ["pins", "inner_mux", "inner_port"], "pins"),
        ("inner_port", ["pins"], "pins"),
        ("inner_port", ["pins", "inner_mux"], "inner_mux"),
        ("inner_port", ["pins", "inner_mux", "inner_port"], "inner_port"),
        ("inner_port", ["pins", "inner_port", "outer_mux"], "outer_mux"),
        ("inner_port", ["pins", "inner_mux", "outer_port"], "outer_port"),
        ("inner_port", list(PATHS), "outer_port"),
    ],
)
def test_the_frequency_that_applies_is_checked(
    set_core_config: SetCoreConfigCallable,
    bus_id: str,
    set_on: list[str],
    owner: str,
) -> None:
    settings = {name: {CONF_FREQUENCY: 100e3} for name in set_on}
    settings[owner] = {CONF_FREQUENCY: 400e3}
    _set_up_buses(set_core_config, settings)
    _check_device(bus_id, min_frequency="400kHz", max_frequency="400kHz")
    with pytest.raises(cv.Invalid, match="frequency of over 100kHz") as err:
        _check_device(bus_id, max_frequency="100kHz")
    path = [*PATHS[owner], CONF_FREQUENCY]
    assert err.value.path[-len(path) :] == path


def test_each_setting_is_looked_up_on_its_own(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_up_buses(
        set_core_config,
        {
            "pins": {CONF_FREQUENCY: 400e3, CONF_TIMEOUT: cv.time_period("10ms")},
            "outer_port": {CONF_FREQUENCY: 50e3},
        },
    )
    _check_device("outer_port", max_frequency="100kHz", min_timeout="10ms")
    with pytest.raises(cv.Invalid, match="minimum timeout of 20ms"):
        _check_device("outer_port", max_frequency="100kHz", min_timeout="20ms")


def test_a_setting_nothing_provides_is_still_required(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_up_buses(set_core_config, {"pins": {CONF_FREQUENCY: 50e3}})
    with pytest.raises(cv.Invalid, match="required key not provided"):
        _check_device("inner_port", min_timeout="10ms")


def test_a_multiplexer_on_its_own_port_ends_the_lookup(
    set_core_config: SetCoreConfigCallable,
) -> None:
    full = Config()
    full["mux"] = [
        {
            CONF_ID: ID("mux"),
            CONF_FREQUENCY: 100e3,
            CONF_CHANNELS: [{CONF_ID: ID("port")}],
        }
    ]
    full.declare_ids.append((ID("mux"), ["mux", 0, CONF_ID]))
    full.declare_ids.append((ID("port"), ["mux", 0, CONF_CHANNELS, 0, CONF_ID]))
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full)
    i2c.inherit_settings(ID("port"), ID("mux"), ID("port"))
    with pytest.raises(cv.Invalid, match="required key not provided"):
        _check_device("port", min_timeout="10ms")

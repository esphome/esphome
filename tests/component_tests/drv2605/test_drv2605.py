"""Tests for the drv2605 register values and config checks."""

import pytest

from esphome import config_validation as cv
from esphome.components.drv2605 import (
    CONF_ACTUATOR,
    CONF_AUTO_CALIBRATE,
    CONF_LIBRARY,
    CONF_OVERDRIVE_VOLTAGE,
    CONF_RATED_VOLTAGE,
    CONF_RESONANT_FREQUENCY,
    _validate_config,
    register_values,
    validate_sequence,
)


def test_lra_register_values() -> None:
    config = {
        CONF_ACTUATOR: "LRA",
        CONF_RATED_VOLTAGE: 2.0,
        CONF_OVERDRIVE_VOLTAGE: 2.5,
        CONF_RESONANT_FREQUENCY: 170.0,
    }
    assert register_values(config) == {
        "rated_voltage": 84,
        "overdrive_clamp": 118,
        "drive_time": 24,
    }


def test_lra_overdrive_needs_no_frequency() -> None:
    config = {CONF_ACTUATOR: "LRA", CONF_OVERDRIVE_VOLTAGE: 2.5}
    assert register_values(config) == {"overdrive_clamp": 118}


def test_erm_register_values() -> None:
    config = {CONF_ACTUATOR: "ERM", CONF_OVERDRIVE_VOLTAGE: 3.3}
    assert register_values(config) == {"overdrive_clamp": 153}


def test_unset_values_keep_the_chip_defaults() -> None:
    assert register_values({CONF_ACTUATOR: "LRA"}) == {}


def test_auto_calibrate_defaults_to_lra_only() -> None:
    assert _validate_config({CONF_ACTUATOR: "LRA"})[CONF_AUTO_CALIBRATE] is True
    assert _validate_config({CONF_ACTUATOR: "ERM"})[CONF_AUTO_CALIBRATE] is False


def test_library_follows_the_actuator() -> None:
    assert _validate_config({CONF_ACTUATOR: "LRA"})[CONF_LIBRARY] == "LRA"
    assert _validate_config({CONF_ACTUATOR: "ERM"})[CONF_LIBRARY] == "A"


@pytest.mark.parametrize(
    "config",
    [
        {CONF_ACTUATOR: "LRA", CONF_LIBRARY: "A"},
        {CONF_ACTUATOR: "ERM", CONF_LIBRARY: "LRA"},
        {CONF_ACTUATOR: "ERM", CONF_RESONANT_FREQUENCY: 170.0},
        {CONF_ACTUATOR: "ERM", CONF_RATED_VOLTAGE: 3.0},
        # More than the register can hold
        {CONF_ACTUATOR: "LRA", CONF_OVERDRIVE_VOLTAGE: 5.5},
        {CONF_ACTUATOR: "LRA", CONF_RATED_VOLTAGE: 2.0},
    ],
)
def test_invalid_configs(config: dict) -> None:
    with pytest.raises(cv.Invalid):
        _validate_config(config)


def test_sequence_encodes_waits() -> None:
    assert validate_sequence([1, {"wait": "100ms"}, 47]) == [1, 0x80 | 10, 47]


@pytest.mark.parametrize("sequence", [[], [0], [124], [1] * 9, [{"wait": "1280ms"}]])
def test_invalid_sequences(sequence: list) -> None:
    with pytest.raises(cv.Invalid):
        validate_sequence(sequence)

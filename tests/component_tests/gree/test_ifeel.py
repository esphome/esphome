"""Tests for the GREE iFeel options."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.gree.climate import (
    CONF_IFEEL,
    CONF_IFEEL_INTERVAL,
    _validate_ifeel,
)
from esphome.const import CONF_MODEL, CONF_SENSOR
from esphome.core import CORE, ID, TimePeriod
from esphome.types import ConfigType

SENSOR = {CONF_SENSOR: ID("room_temperature", is_declaration=False)}
INTERVAL = {CONF_IFEEL_INTERVAL: TimePeriod(minutes=3)}


@pytest.mark.parametrize(
    ("config", "message"),
    [
        (
            {CONF_MODEL: "yaa1fb8", CONF_IFEEL: False, **SENSOR, **INTERVAL},
            "'ifeel_interval' requires 'ifeel: true'",
        ),
        (
            {CONF_MODEL: "yac1fb9", CONF_IFEEL: True, **SENSOR},
            "iFeel is only supported for model yaa1fb8",
        ),
        (
            {CONF_MODEL: "yaa1fb8", CONF_IFEEL: True},
            "'ifeel' requires 'sensor'",
        ),
    ],
)
def test_invalid_ifeel_config_is_rejected(config: ConfigType, message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        _validate_ifeel(config)


@pytest.mark.parametrize(
    "config",
    [
        {CONF_MODEL: "yaa1fb8", CONF_IFEEL: True, **SENSOR, **INTERVAL},
        {CONF_MODEL: "yaa1fb8", CONF_IFEEL: False},
        {CONF_MODEL: "yan", CONF_IFEEL: False},
    ],
)
def test_valid_ifeel_config_is_accepted(config: ConfigType) -> None:
    assert _validate_ifeel(config) is config


def test_ifeel_emits_its_defines_and_the_default_interval(
    generate_main: Callable[[Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("yaa1fb8_ifeel.yaml"))
    assert {"USE_GREE_IFEEL", "USE_GREE_YAA1FB8"} <= {
        define.name for define in CORE.defines
    }
    assert "yaa1fb8_climate->set_ifeel_interval(120000);" in main_cpp


def test_other_models_leave_the_ifeel_defines_out(
    generate_main: Callable[[Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path("yan.yaml"))
    defines = {define.name for define in CORE.defines}
    assert "USE_GREE_IFEEL" not in defines
    assert "USE_GREE_YAA1FB8" not in defines

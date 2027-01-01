"""Tests for the shared validation of the midea platforms."""

import pytest

from esphome import config_validation as cv
from esphome.components.midea.binary_sensor import (
    FINAL_VALIDATE_SCHEMA as BINARY_SENSOR_FINAL_VALIDATE,
)
from esphome.components.midea.climate import CONF_MIDEA_ID
from esphome.components.midea.sensor import (
    FINAL_VALIDATE_SCHEMA as SENSOR_FINAL_VALIDATE,
)
from esphome.config import Config
from esphome.const import CONF_NAME, CONF_PLATFORM
from esphome.core import ID
import esphome.final_validate as fv
from esphome.types import ConfigType


def _entry(climate: str, *keys: str) -> ConfigType:
    return {
        CONF_PLATFORM: "midea",
        CONF_MIDEA_ID: ID(climate),
        **{key: {CONF_NAME: key} for key in keys},
    }


def _set_entries(domain: str, *entries: ConfigType) -> None:
    full = Config()
    full[domain] = list(entries)
    fv.full_config.set(full)


def test_same_key_twice_for_a_climate_is_rejected() -> None:
    entries = _entry("ac", "error_code"), _entry("ac", "total_energy", "error_code")
    _set_entries("sensor", *entries)
    with pytest.raises(cv.Invalid, match="'error_code' is already set") as err:
        SENSOR_FINAL_VALIDATE(entries[1])
    assert err.value.path == ["error_code"]


def test_binary_sensor_uses_its_own_domain() -> None:
    entries = _entry("ac", "defrost"), _entry("ac", "defrost")
    _set_entries("binary_sensor", *entries)
    with pytest.raises(cv.Invalid, match="another binary_sensor entry"):
        BINARY_SENSOR_FINAL_VALIDATE(entries[0])


def test_separate_keys_and_other_climates_are_allowed() -> None:
    entries = (
        _entry("ac", "error_code"),
        _entry("ac", "total_energy"),
        _entry("ac2", "error_code"),
    )
    _set_entries("sensor", *entries)
    for entry in entries:
        assert SENSOR_FINAL_VALIDATE(entry) == entry

"""Tests for the kamstrup_kmp heat energy unit check."""

import pytest

from esphome import config_validation as cv
from esphome.components.kamstrup_kmp import sensor as kamstrup_kmp
from esphome.const import CONF_UNIT_OF_MEASUREMENT


@pytest.mark.parametrize("unit", ["GJ", "MWh", "kWh", "kcal", "Gcal"])
def test_accepts_a_convertible_unit(unit: str) -> None:
    config = {CONF_UNIT_OF_MEASUREMENT: unit}
    assert kamstrup_kmp.validate_heat_energy_unit(config) is config


@pytest.mark.parametrize("unit", ["kwh", "GJ ", "MMBtu", "m3", ""])
def test_refuses_a_unit_it_cannot_convert_to(unit: str) -> None:
    with pytest.raises(cv.Invalid, match="must be one of"):
        kamstrup_kmp.validate_heat_energy_unit({CONF_UNIT_OF_MEASUREMENT: unit})

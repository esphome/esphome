"""The atm90e32 calibration numbers need usable min/max/step ranges."""

import math

import pytest

from esphome import config_validation as cv
from esphome.components.atm90e32.number import (
    REFERENCE_CURRENT_PHASE_SCHEMA,
    REFERENCE_VOLTAGE_PHASE_SCHEMA,
)


@pytest.mark.parametrize(
    "schema",
    [REFERENCE_VOLTAGE_PHASE_SCHEMA, REFERENCE_CURRENT_PHASE_SCHEMA],
)
@pytest.mark.parametrize(
    "extra",
    [
        {"min_value": 260.0, "max_value": 100.0},
        {"min_value": 100.0, "max_value": 100.0},
        {"step": 0.0},
        {"step": -0.1},
    ],
)
def test_degenerate_number_ranges_are_rejected(schema, extra):
    """An inverted or empty range and a non-positive step break the HA entity."""
    config = {"id": "phase_a"}
    config.update(extra)
    with pytest.raises(cv.Invalid):
        schema(config)


@pytest.mark.parametrize(
    "schema",
    [REFERENCE_VOLTAGE_PHASE_SCHEMA, REFERENCE_CURRENT_PHASE_SCHEMA],
)
def test_usable_number_ranges_validate(schema):
    """The defaults and an explicit usable range keep validating."""
    schema({"id": "phase_a"})
    schema({"id": "phase_a", "min_value": 0.0, "max_value": 500.0, "step": 0.5})


def test_nan_step_is_rejected():
    """A NaN step cannot scale anything."""
    with pytest.raises(cv.Invalid):
        REFERENCE_VOLTAGE_PHASE_SCHEMA({"id": "phase_a", "step": math.nan})

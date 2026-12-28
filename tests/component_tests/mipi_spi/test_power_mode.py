"""Validate power-mode actions against the referenced display controller."""

import pytest

from esphome import config_validation as cv
from esphome.components.mipi_spi.display import (
    MODELS,
    _final_validate,
    _power_mode_wake_delay,
    _register_power_mode_target,
)
from esphome.const import CONF_ID, CONF_MODEL
from esphome.core import ID


def test_power_modes_validate_the_target_model():
    """Keep unsupported displays valid unless a power action targets them."""
    target = ID("target")
    _register_power_mode_target({CONF_ID: target})

    with pytest.raises(
        cv.Invalid, match="Panel power modes are not supported by CUSTOM"
    ):
        _final_validate({CONF_ID: ID("target"), CONF_MODEL: "CUSTOM"})


@pytest.mark.parametrize("model", ["ES3C35P", "ES3C35P-NS"])
def test_st77922_presets_share_wake_timing(model):
    """Both board presets inherit the ST77922 capability."""
    assert _power_mode_wake_delay(MODELS[model]) == 120

"""Validate humidifier ranges without depending on a platform."""

import math

import pytest

from esphome.components.humidifier import (
    CONF_HUMIDITY_STEP,
    CONF_MAX_HUMIDITY,
    CONF_MIN_HUMIDITY,
    validate_range,
)
import esphome.config_validation as cv


@pytest.mark.parametrize(
    ("minimum", "maximum", "step", "valid"),
    [
        (0, 100, 1, True),
        (30, 70, 2.5, False),
        (30.5, 70.5, 1, False),
        (30, 70.5, 1, False),
        (30, 70, 5, True),
        (-1, 70, 1, False),
        (30, 101, 1, False),
        (70, 30, 1, False),
        (30, 30, 1, False),
        (30, 70, 0, False),
        (30, 70, -1, False),
        (30, 70, 41, False),
        (30, 70, 3, False),
        (math.nan, 70, 1, False),
        (30, 70, math.inf, False),
    ],
)
def test_validate_range(minimum, maximum, step, valid):
    config = {
        CONF_MIN_HUMIDITY: minimum,
        CONF_MAX_HUMIDITY: maximum,
        CONF_HUMIDITY_STEP: step,
    }
    if valid:
        assert validate_range(config) is config
    else:
        with pytest.raises(cv.Invalid):
            validate_range(config)

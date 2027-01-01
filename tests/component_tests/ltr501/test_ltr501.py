"""Tests for the ltr501 ALS gain and integration time validation."""

import pytest

from esphome import config_validation as cv
from esphome.components.ltr501.sensor import validate_als_gain_and_integration_time
from esphome.const import CONF_GAIN, CONF_INTEGRATION_TIME


@pytest.mark.parametrize(
    ("gain", "integration_time"),
    [("1X", 50), ("1X", 100), ("150X", 100), ("150X", 200), ("150X", 400)],
)
def test_valid_gain_and_integration_time(gain: str, integration_time: int) -> None:
    config = {CONF_GAIN: gain, CONF_INTEGRATION_TIME: integration_time}
    assert validate_als_gain_and_integration_time(config) is config


@pytest.mark.parametrize(
    ("gain", "integration_time"),
    [("1X", 200), ("1X", 400), ("150X", 50)],
)
def test_invalid_gain_and_integration_time(gain: str, integration_time: int) -> None:
    with pytest.raises(cv.Invalid):
        validate_als_gain_and_integration_time(
            {CONF_GAIN: gain, CONF_INTEGRATION_TIME: integration_time}
        )

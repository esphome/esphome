"""The dimmer ranges of the tuya light and cover must be usable."""

import pytest

from esphome import config_validation as cv
from esphome.components.tuya.cover import CONFIG_SCHEMA as COVER_SCHEMA
from esphome.components.tuya.light import CONFIG_SCHEMA as LIGHT_SCHEMA


def base_light(**extra):
    config = {"id": "tuya_light", "dimmer_datapoint": 1}
    config.update(extra)
    return config


def base_cover(**extra):
    config = {"id": "tuya_cover", "position_datapoint": 1}
    config.update(extra)
    return config


@pytest.mark.parametrize(
    "config",
    [
        # max_value divides the raw value to a brightness, so 0 never works
        base_light(max_value=0),
        base_light(color_temperature_max_value=0),
        # the cover divides by max_value - min_value on every position update
        base_cover(min_value=0, max_value=0),
        base_cover(min_value=50, max_value=50),
    ],
)
def test_degenerate_ranges_are_rejected(config):
    """A degenerate range divides by zero in the generated code."""
    with pytest.raises(cv.Invalid):
        LIGHT_SCHEMA(config) if "dimmer_datapoint" in config else COVER_SCHEMA(config)


def test_light_max_value_must_exceed_min_value():
    """An inverted range maps every brightness past the dimmer bounds."""
    with pytest.raises(cv.Invalid):
        LIGHT_SCHEMA(base_light(min_value=50, max_value=50))
    with pytest.raises(cv.Invalid):
        LIGHT_SCHEMA(base_light(min_value=80, max_value=30))


def test_light_values_must_be_usable():
    """Negative bounds cannot map unsigned datapoint values."""
    with pytest.raises(cv.Invalid):
        LIGHT_SCHEMA(base_light(min_value=-5))
    with pytest.raises(cv.Invalid):
        LIGHT_SCHEMA(base_light(max_value=-5))


def test_cover_min_value_must_be_usable():
    """A negative min_value underflows the unsigned position arithmetic."""
    with pytest.raises(cv.Invalid):
        COVER_SCHEMA(base_cover(min_value=-5, max_value=100))


def test_usable_ranges_still_validate():
    """Explicit usable ranges and the defaults keep validating."""
    LIGHT_SCHEMA(base_light(min_value=10, max_value=255))
    LIGHT_SCHEMA(base_light(color_temperature_max_value=400))
    COVER_SCHEMA(base_cover(min_value=0, max_value=100))
    COVER_SCHEMA(base_cover(min_value=10, max_value=200))

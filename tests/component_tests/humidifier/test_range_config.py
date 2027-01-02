"""Validate humidifier ranges without depending on a platform."""

import pytest

from esphome.components.humidifier import (
    _SCHEMA,
    CONF_HUMIDITY_STEP,
    CONF_MAX_HUMIDITY,
    CONF_MIN_HUMIDITY,
    final_validate,
    validate_range,
)
import esphome.config_validation as cv
from esphome.const import CONF_NAME


@pytest.mark.parametrize(
    ("minimum", "maximum", "step"),
    [
        (0, 100, 1),
        (30, 70, 5),
        (0, 100, 100),
    ],
)
def test_validate_range_accepts(minimum: int, maximum: int, step: int) -> None:
    config = {
        CONF_MIN_HUMIDITY: minimum,
        CONF_MAX_HUMIDITY: maximum,
        CONF_HUMIDITY_STEP: step,
    }
    assert validate_range(config) is config


@pytest.mark.parametrize(
    ("minimum", "maximum", "step", "expected_path"),
    [
        (70, 30, 1, [CONF_MIN_HUMIDITY]),
        (30, 30, 1, [CONF_MIN_HUMIDITY]),
        (30, 70, 3, [CONF_HUMIDITY_STEP]),
        (0, 100, 7, [CONF_HUMIDITY_STEP]),
    ],
)
def test_validate_range_rejects(
    minimum: int, maximum: int, step: int, expected_path: list[str]
) -> None:
    config = {
        CONF_MIN_HUMIDITY: minimum,
        CONF_MAX_HUMIDITY: maximum,
        CONF_HUMIDITY_STEP: step,
    }
    with pytest.raises(cv.Invalid) as err:
        validate_range(config)
    assert err.value.path == expected_path


@pytest.mark.parametrize(
    "overrides",
    [
        {CONF_MIN_HUMIDITY: 30.5},
        {CONF_MIN_HUMIDITY: -1},
        {CONF_MAX_HUMIDITY: 101},
        {CONF_HUMIDITY_STEP: 0},
        {CONF_HUMIDITY_STEP: 2.5},
    ],
)
def test_schema_rejects_invalid_field_values(overrides: dict[str, float]) -> None:
    config = {
        CONF_NAME: "test",
        CONF_MIN_HUMIDITY: 0,
        CONF_MAX_HUMIDITY: 100,
        CONF_HUMIDITY_STEP: 1,
    }
    config.update(overrides)
    with pytest.raises(cv.Invalid):
        _SCHEMA(config)


def test_final_validate_reports_the_entry_index() -> None:
    config = [
        {CONF_MIN_HUMIDITY: 0, CONF_MAX_HUMIDITY: 100, CONF_HUMIDITY_STEP: 1},
        {CONF_MIN_HUMIDITY: 70, CONF_MAX_HUMIDITY: 30, CONF_HUMIDITY_STEP: 1},
    ]
    with pytest.raises(cv.Invalid) as err:
        final_validate(config)
    assert err.value.path == [1, CONF_MIN_HUMIDITY]

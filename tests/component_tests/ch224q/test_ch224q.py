"""Tests for the ch224q max_voltage option and the voltages it allows."""

from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components.ch224q import CONFIG_SCHEMA, DOMAIN, allowed_voltages
from esphome.const import CONF_ID, CONF_MAX_VOLTAGE
from esphome.core import CORE, ID


@pytest.mark.parametrize(
    ("value", "expected"), [("5V", 5), (9, 9), ("20.0V", 20), ("28V", 28)]
)
def test_valid_max_voltage(value: Any, expected: int) -> None:
    assert CONFIG_SCHEMA({CONF_MAX_VOLTAGE: value})[CONF_MAX_VOLTAGE] == expected


def test_28v_must_be_enabled() -> None:
    assert CONFIG_SCHEMA({})[CONF_MAX_VOLTAGE] == 20


@pytest.mark.parametrize("value", ["10V", "20.5V", "48V", "high"])
def test_invalid_max_voltage(value: str) -> None:
    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA({CONF_MAX_VOLTAGE: value})


def test_allowed_voltages_come_from_the_selected_hub() -> None:
    first = ID("first", is_declaration=True)
    second = ID("second", is_declaration=True)
    CORE.config = {
        DOMAIN: [
            {CONF_ID: first, CONF_MAX_VOLTAGE: 12},
            {CONF_ID: second, CONF_MAX_VOLTAGE: 28},
        ]
    }
    assert allowed_voltages(ID("first")) == (5, 9, 12)
    assert allowed_voltages(ID("second")) == (5, 9, 12, 15, 20, 28)

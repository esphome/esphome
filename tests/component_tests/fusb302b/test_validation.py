"""Tests for the fusb302b request voltage validation."""

from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.automation import ACTION_REGISTRY
from esphome.components.fusb302b import (
    CONF_PPS,
    CONF_REQUEST_VOLTAGE,
    _validate_pps,
    validate_pps_voltage,
    validate_request_voltage,
)

ACTION: str = "fusb302b.request_voltage"


@pytest.mark.parametrize(
    ("value", "expected"),
    [
        ("7.4V", 7.4),
        (7.4, 7.4),
        ("11.0", 11),
        ("9V", 9),
        ("9.0", 9),
        (9, 9),
        ("5V", 5),
        ("20.0V", 20),
    ],
)
@pytest.mark.parametrize("validator", [validate_request_voltage, validate_pps_voltage])
def test_valid_voltage(validator: Any, value: Any, expected: float) -> None:
    result = validator(value)
    assert result == expected
    # Whole volts stay integers, so they also work without PPS
    assert isinstance(result, int) == (expected == int(expected))


@pytest.mark.parametrize(
    ("value", "match"),
    [
        (7.45, "7.45 V is not possible: use whole volts, or steps of 0.1 V"),
        ("7.45V", "7.45 V is not possible"),
        ("4.9V", "value must be at least 5.0"),
        (25, "value must be at most 20.0"),
        ("abc", None),
    ],
)
def test_invalid_voltage(value: Any, match: str | None) -> None:
    with pytest.raises(cv.Invalid, match=match):
        validate_request_voltage(value)


@pytest.mark.parametrize(
    ("voltage", "pps"),
    [
        (5, False),
        (5, True),
        (9, False),
        (9, True),
        (20, False),
        (20, True),
        (7.4, True),
    ],
)
def test_valid_pps_setting(voltage: float, pps: bool) -> None:
    # Whole volts need no PPS; a decimal voltage does
    config = {CONF_REQUEST_VOLTAGE: voltage, CONF_PPS: pps}
    assert _validate_pps(config) == config


def test_decimal_voltage_without_pps() -> None:
    with pytest.raises(
        cv.Invalid, match=r"Requesting 7.4 V needs 'pps: true'; without it"
    ) as err:
        _validate_pps({CONF_REQUEST_VOLTAGE: 7.4, CONF_PPS: False})
    assert err.value.path == [CONF_REQUEST_VOLTAGE]


@pytest.mark.parametrize(("value", "expected"), [(7.4, 7.4), ("9V", 9)])
def test_action_accepts_decimal_voltage(value: Any, expected: float) -> None:
    # The action cannot see the pps option; without it the C++ side uses the fixed supply rule
    config = ACTION_REGISTRY[ACTION].schema({"id": "pd", "voltage": value})
    assert config["voltage"] == expected


def test_action_rejects_uneven_voltage() -> None:
    with pytest.raises(cv.Invalid, match="7.45 V is not possible"):
        ACTION_REGISTRY[ACTION].schema({"id": "pd", "voltage": 7.45})

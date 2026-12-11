"""Tests for the accuracy_decimals bounds check."""

import pytest

from esphome.components.sensor import validate_accuracy_decimals
import esphome.config_validation as cv


def test_accuracy_decimals_accepts_values_within_int8() -> None:
    """Values within int8_t range are kept, including the negative ones.

    The C++ formatter handles negative values by rounding the state to
    tens (-1) or hundreds (-2), and the integration test fixture uses -2.
    """
    assert validate_accuracy_decimals(-128) == -128
    assert validate_accuracy_decimals(-2) == -2
    assert validate_accuracy_decimals(0) == 0
    assert validate_accuracy_decimals(2) == 2
    assert validate_accuracy_decimals(127) == 127


def test_accuracy_decimals_rejects_values_beyond_int8() -> None:
    """The C++ field is int8_t, values outside -128..127 would silently wrap.

    accuracy_decimals: 200 used to pass validation and become -56 after the
    int8_t conversion, driving garbage into the state formatting.
    """
    with pytest.raises(cv.Invalid):
        validate_accuracy_decimals(128)
    with pytest.raises(cv.Invalid):
        validate_accuracy_decimals(200)
    with pytest.raises(cv.Invalid):
        validate_accuracy_decimals(-129)

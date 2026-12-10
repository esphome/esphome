"""Validate rp2040_pio_led_strip timing parsing."""

import pytest

from esphome import config_validation as cv
from esphome.components.rp2040_pio_led_strip.light import _validate_timing


@pytest.mark.parametrize("value", [20, None, "us", "abcus"])
def test_malformed_timing_raises_invalid(value: object) -> None:
    """A malformed timing must raise Invalid, not AttributeError/ValueError."""
    with pytest.raises(cv.Invalid):
        _validate_timing(value)  # type: ignore[arg-type]


@pytest.mark.parametrize("value", ["0us", "-5us", "infus", "nanus"])
def test_non_positive_timing_rejected(value: str) -> None:
    """Timings that would produce invalid PIO delays are rejected."""
    with pytest.raises(cv.Invalid):
        _validate_timing(value)


@pytest.mark.parametrize(
    ("value", "expected"), [("20us", 20.0), ("0.5us", 0.5), ("125us", 125.0)]
)
def test_valid_timing(value: str, expected: float) -> None:
    """Valid timings are returned as floats."""
    assert _validate_timing(value) == expected

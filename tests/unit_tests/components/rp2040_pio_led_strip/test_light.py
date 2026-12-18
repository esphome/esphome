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


@pytest.mark.parametrize("value", ["0.001us", "0.004us"])
def test_sub_cycle_timing_rejected(value: str) -> None:
    """A positive timing below one PIO clock rounds to 0 cycles, which the
    assembly would emit as a negative delay ("set pins, x [-1]"); reject it."""
    with pytest.raises(cv.Invalid, match="one PIO clock cycle"):
        _validate_timing(value)


@pytest.mark.parametrize(
    ("value", "expected"), [("0.35us", 0.35), ("0.8us", 0.8), ("2.22us", 2.22)]
)
def test_valid_timing(value: str, expected: float) -> None:
    """Valid timings (within the PIO program size once converted to cycles) are returned as floats."""
    assert _validate_timing(value) == expected


@pytest.mark.parametrize("value", ["2.5us", "20us", "125us"])
def test_overlong_timing_rejected(value: str) -> None:
    """Timings that exceed the PIO program size in cycles are rejected.

    At 57.5MHz, 2.5us is 144 cycles: beyond the initial set-pins delay plus
    three nop[31] instructions (128 cycles), a pulse cannot be represented
    by the generated program ("20us" is 1150 cycles, "125us" is 7188).
    """
    with pytest.raises(cv.Invalid, match="Timing is too long"):
        _validate_timing(value)

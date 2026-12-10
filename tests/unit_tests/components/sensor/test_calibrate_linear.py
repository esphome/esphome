"""Tests for the calibrate_linear least-squares fit."""

import pytest

from esphome.components.sensor import fit_linear


def test_fit_linear_linear_input_output() -> None:
    """A regular dataset still fits y = 2x + 1."""
    k, b = fit_linear([1.0, 2.0, 3.0], [3.0, 5.0, 7.0])
    assert k == pytest.approx(2.0)
    assert b == pytest.approx(1.0)


@pytest.mark.parametrize(
    ("y_values", "expected_b"),
    [
        ([0.0, 0.0, 0.0], 0.0),
        ([5.0, 5.0, 5.0], 5.0),
    ],
)
def test_fit_linear_constant_output(y_values: list[float], expected_b: float) -> None:
    """All 'to' values equal must fit the constant line y = mean(y).

    Zero-calibrating a sensor is a valid configuration, but a constant y
    vector has zero variance, so the correlation coefficient used to divide
    by zero instead of returning the flat fit.
    """
    k, b = fit_linear([1.0, 2.0, 3.0], y_values)
    assert k == 0.0
    assert b == pytest.approx(expected_b)


def test_fit_linear_constant_input_raises() -> None:
    """All 'from' values equal leave the slope undefined, so fit_linear raises."""
    with pytest.raises(ValueError, match="at least two different x values"):
        fit_linear([2.0, 2.0, 2.0], [1.0, 2.0, 3.0])

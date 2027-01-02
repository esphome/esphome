"""Least squares fit of the calibrate_linear sensor filter."""

import pytest

from esphome.components.sensor import fit_linear


@pytest.mark.parametrize(
    ("x", "y", "slope", "bias"),
    [
        ([0.0, 10.0], [1.0, 21.0], 2.0, 1.0),
        ([0.0, 1.0, 2.0], [0.0, 1.0, 5.0], 2.5, -0.5),
        ([0.0, 1.0], [3.0, 1.0], -2.0, 3.0),
        # All outputs equal: there is no spread to divide by
        ([0.0, 10.0, 20.0], [5.0, 5.0, 5.0], 0.0, 5.0),
    ],
)
def test_fit_linear(x: list[float], y: list[float], slope: float, bias: float) -> None:
    """The fit gives the slope and bias of the least squares line."""
    assert fit_linear(x, y) == pytest.approx((slope, bias))

"""Validation of the calibrate_polynomial sensor filter."""

import pytest

from esphome.components.sensor import validate_filters
import esphome.config_validation as cv


def _filter(degree: int, *datapoints: str) -> list[dict]:
    return [{"calibrate_polynomial": {"degree": degree, "datapoints": [*datapoints]}}]


@pytest.mark.parametrize(
    ("degree", "datapoints", "maximum"),
    [
        (2, ("0 -> 0", "10 -> 11"), 1),
        # Three points, but only two different inputs
        (2, ("20.1 -> 20", "20.1 -> 20.4", "35.6 -> 36"), 1),
        (1, ("5 -> 1", "5.0 -> 2"), 0),
    ],
)
def test_degree_needs_enough_different_inputs(
    degree: int, datapoints: tuple[str, ...], maximum: int
) -> None:
    """A fit of degree n is only defined by more than n different inputs."""
    with pytest.raises(cv.Invalid, match=f"given datapoints is {maximum} "):
        validate_filters(_filter(degree, *datapoints))


def test_repeated_input_is_fine_with_enough_others() -> None:
    """Measuring the same input twice is valid when the other points define the fit."""
    validate_filters(_filter(1, "20.1 -> 20", "20.1 -> 20.4", "35.6 -> 36"))

"""Tests for the open_end_margin option of the current_based cover."""

import pytest

from esphome import config_validation as cv
from esphome.components.current_based.cover import _validate_open_end_margin
from esphome.types import ConfigType

OPEN_DURATION = cv.TimePeriod(seconds=10)


@pytest.mark.parametrize(
    "options",
    [
        {},
        {"open_end_margin": cv.TimePeriod(milliseconds=300)},
        {
            "open_end_margin": cv.TimePeriod(milliseconds=5000),
            "reference_run_every": 5,
        },
    ],
)
def test_accepts(options: ConfigType) -> None:
    """A margin up to half of the run is valid, with or without the interval."""
    config = {"open_duration": OPEN_DURATION, **options}
    assert _validate_open_end_margin(config) == config


@pytest.mark.parametrize(
    ("options", "message"),
    [
        ({"open_end_margin": cv.TimePeriod(milliseconds=5001)}, "at most half of"),
        ({"reference_run_every": 5}, "requires open_end_margin"),
    ],
)
def test_rejects(options: ConfigType, message: str) -> None:
    """The margin must leave a way to run, and the interval needs a margin."""
    with pytest.raises(cv.Invalid, match=message):
        _validate_open_end_margin({"open_duration": OPEN_DURATION, **options})

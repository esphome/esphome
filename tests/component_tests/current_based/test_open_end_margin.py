"""Tests for the open_end_margin option of the current_based cover."""

import pytest

from esphome import config_validation as cv
from esphome.components.current_based.cover import CONFIG_SCHEMA, _open_end
from esphome.types import ConfigType


def _config(options: ConfigType) -> ConfigType:
    return {
        "id": "cover_id",
        "name": "Cover",
        "stop_action": [{"delay": "1s"}],
        "open_sensor": "motor_current",
        "open_moving_current_threshold": 0.5,
        "open_duration": "10s",
        "open_action": [{"delay": "1s"}],
        "close_sensor": "motor_current",
        "close_moving_current_threshold": 0.5,
        "close_duration": "10s",
        "close_action": [{"delay": "1s"}],
        **options,
    }


@pytest.mark.parametrize(
    "options",
    [
        {},
        {"open_end_margin": "10ms"},
        {"open_end_margin": "5s", "reference_run_every": 2},
        {"open_end_margin": "300ms", "reference_run_every": 255},
    ],
)
def test_accepts(options: ConfigType) -> None:
    """A margin up to half of the run is valid, with or without the interval."""
    CONFIG_SCHEMA(_config(options))


@pytest.mark.parametrize(
    ("options", "message"),
    [
        ({"open_end_margin": "9ms"}, "at least"),
        ({"open_end_margin": "5001ms"}, "at most half of open_duration"),
        ({"reference_run_every": 5}, "requires 'open_end_margin'"),
        ({"open_end_margin": "300ms", "reference_run_every": 1}, "at least 2"),
        ({"open_end_margin": "300ms", "reference_run_every": 256}, "at most 255"),
    ],
)
def test_rejects(options: ConfigType, message: str) -> None:
    """The margin must leave a way to run, and the interval needs a margin."""
    with pytest.raises(cv.Invalid, match=message):
        CONFIG_SCHEMA(_config(options))


@pytest.mark.parametrize(
    ("margin", "open_duration", "close_duration"),
    [
        (300, 12000, 10000),  # opens slower
        (1000, 10000, 10000),  # equally fast
        (1000, 10000, 12000),  # closes slower: taken as equally fast
    ],
)
def test_open_end_matches_the_time_to_the_end(
    margin: int, open_duration: int, close_duration: int
) -> None:
    """From the early stop, time_to_end_() of the C++ code takes the margin to the open end."""
    open_end = _open_end(margin, open_duration, close_duration)
    part = 1.0 - 1.0 / open_end
    slower = max(open_duration - close_duration, 0)
    assert part * (open_duration - slower + part * slower) == pytest.approx(margin)

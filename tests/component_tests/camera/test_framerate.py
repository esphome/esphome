"""Tests for the frame rate validation that cameras share."""

import pytest

from esphome.components import camera
import esphome.config_validation as cv


@pytest.mark.parametrize(
    ("value", "expected"), [("1 fps", 1), ("15fps", 15), ("60 fps", 60)]
)
def test_whole_framerate(value: str, expected: int) -> None:
    framerate = camera.WHOLE_FRAMERATE_SCHEMA(value)
    assert framerate == expected
    assert isinstance(framerate, int)


@pytest.mark.parametrize("value", ["0 fps", "0.5 fps", "7.5 fps", "61 fps"])
def test_whole_framerate_refuses(value: str) -> None:
    with pytest.raises(cv.Invalid):
        camera.WHOLE_FRAMERATE_SCHEMA(value)


@pytest.mark.parametrize(
    ("value", "interval"), [("0 fps", 0), ("0.1 fps", 10000), ("1 fps", 1000)]
)
def test_idle_framerate_as_interval(value: str, interval: int) -> None:
    framerate = camera.IDLE_FRAMERATE_SCHEMA(value)
    assert camera.idle_update_interval(framerate) == interval


def test_idle_framerate_refuses_more_than_one_per_second() -> None:
    with pytest.raises(cv.Invalid):
        camera.IDLE_FRAMERATE_SCHEMA("2 fps")

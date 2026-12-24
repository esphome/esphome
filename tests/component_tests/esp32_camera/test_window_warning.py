"""Tests for the esp32_camera window bounds warning."""

import pytest

from esphome.components.const import CONF_WINDOW
from esphome.components.esp32_camera import _check_window_fits
from esphome.const import (
    CONF_HEIGHT,
    CONF_OFFSET_X,
    CONF_OFFSET_Y,
    CONF_RESOLUTION,
    CONF_WIDTH,
)


def _check(resolution: str, window: tuple[int, int, int, int]) -> None:
    offset_x, offset_y, width, height = window
    _check_window_fits(
        {
            CONF_RESOLUTION: resolution,
            CONF_WINDOW: {
                CONF_OFFSET_X: offset_x,
                CONF_OFFSET_Y: offset_y,
                CONF_WIDTH: width,
                CONF_HEIGHT: height,
            },
        }
    )


@pytest.mark.parametrize(
    ("resolution", "window"),
    [
        # A window that exactly fills the frame stays quiet.
        ("QVGA", (0, 0, 320, 240)),
        # Filling a larger frame from an offset fits.
        ("VGA", (100, 0, 320, 240)),
        # A window inside the frame stays quiet.
        ("QVGA", (100, 0, 200, 200)),
        # The driver's portrait full HD frame is 1088 pixels wide.
        ("PFHD", (0, 0, 1088, 1920)),
        ("1080X1920", (0, 0, 1088, 1920)),
    ],
)
def test_window_inside_frame_is_quiet(
    caplog: pytest.LogCaptureFixture,
    resolution: str,
    window: tuple[int, int, int, int],
) -> None:
    _check(resolution, window)
    assert "camera window" not in caplog.text


@pytest.mark.parametrize(
    ("resolution", "window", "expected"),
    [
        # One pixel of overflow on the height axis.
        ("QVGA", (0, 1, 320, 240), "from (0,1) to (320,241) reaches past the 320x240"),
        # The same frame size spelled as a size instead of an alias.
        ("320X240", (100, 0, 320, 240), "to (420,240) reaches past the 320x240"),
        ("VGA", (1, 0, 640, 480), "to (641,480) reaches past the 640x480"),
        ("PFHD", (0, 0, 1089, 1920), "to (1089,1920) reaches past the 1088x1920"),
        # Larger than the frame itself.
        ("QVGA", (0, 0, 400, 100), "to (400,100) reaches past the 320x240"),
    ],
)
def test_window_past_frame_warns(
    caplog: pytest.LogCaptureFixture,
    resolution: str,
    window: tuple[int, int, int, int],
    expected: str,
) -> None:
    _check(resolution, window)
    assert expected in caplog.text

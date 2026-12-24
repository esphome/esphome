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


@pytest.mark.parametrize(
    ("resolution", "window", "expected"),
    [
        # A window that exactly fills the frame stays quiet.
        ("QVGA", (0, 0, 320, 240), ""),
        # Filling a larger frame from an offset fits.
        ("VGA", (100, 0, 320, 240), ""),
        # A window inside the frame stays quiet.
        ("QVGA", (100, 0, 200, 200), ""),
        # One pixel of overflow on the height axis, full-resolution window.
        ("QVGA", (0, 1, 320, 240), "the offset is preserved there only while"),
        # A full-resolution window with an offset keeps it on an SC101IOT, whose
        # readout is larger, but not on an SC030IOT.
        ("320X240", (100, 0, 320, 240), "the offset is preserved there only while"),
        # A VGA window is the whole SC030IOT readout, so its offset is clamped to 0.
        ("VGA", (1, 0, 640, 480), "640x480 for SC030IOT"),
        # The same frame size spelled as an alias must be checked as well.
        ("QVGA", (100, 0, 320, 240), "the offset is preserved there only while"),
        # Larger than the frame itself: only a smaller window fits.
        ("QVGA", (0, 0, 400, 100), "reduce its size to fit"),
        # Not the resolution and reaching past it: the SC sensors reject it.
        ("QVGA", (100, 0, 300, 240), "cannot be used there"),
    ],
)
def test_window_bounds_warning(
    caplog: pytest.LogCaptureFixture,
    resolution: str,
    window: tuple[int, int, int, int],
    expected: str,
) -> None:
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

    if not expected:
        assert "camera window" not in caplog.text
        return
    assert "camera window" in caplog.text
    assert expected in caplog.text

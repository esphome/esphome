"""The weikai crystal frequency must be usable for the baud divisor."""

import pytest

from esphome import config_validation as cv
from esphome.components.weikai import WKBASE_SCHEMA


def _base(**extra):
    config = {
        "id": "weikai_hub",
        "uart": [
            {
                "id": "weikai_uart",
                "baud_rate": 9600,
            }
        ],
    }
    config.update(extra)
    return config


@pytest.mark.parametrize(
    "crystal",
    [0, -14745600, 8],
)
def test_crystals_that_zero_the_baud_divisor_are_rejected(crystal):
    """weikai.cpp clamps the baud rate to crystal/16; below 16 that clamp is 0.

    The divisor then computes crystal / (0 * 16) - 1, which divides by zero on
    the ESP at setup instead of raising a config error.
    """
    with pytest.raises(cv.Invalid):
        WKBASE_SCHEMA(_base(crystal=crystal))


@pytest.mark.parametrize(
    "crystal",
    [16, 3686400, 14745600],
)
def test_usable_crystals_validate(crystal):
    """Crystals that keep the clamped baud rate at 1 or above still validate."""
    WKBASE_SCHEMA(_base(crystal=crystal))

"""Validation of the spinbox range."""

import pytest

from esphome import config_validation as cv
from esphome.components.lvgl.widgets.spinbox import SPINBOX_SCHEMA

INT32_MAX = 2**31 - 1
INT32_MIN = -1 - INT32_MAX


@pytest.mark.parametrize(
    "config",
    [
        # 99999999.99 * 100 = 9999999990, which does not fit in the 32-bit
        # range lv_spinbox_set_range() takes, so the generated C++ constant
        # silently truncates at compile time.
        pytest.param(
            {
                "range_from": 0,
                "range_to": 99999999.99,
                "digits": 10,
                "decimal_places": 2,
            },
            id="range_to-overflow",
        ),
        # -5000.0 * 10**6 = -5000000000 < -2**31
        pytest.param(
            {"range_from": -5000.0, "range_to": 0, "digits": 10, "decimal_places": 6},
            id="range_from-overflow",
        ),
    ],
)
def test_scaled_range_must_fit_in_int32(config: dict) -> None:
    """The widget's range is the configured one scaled by 10**decimal_places, and
    codegen writes it into `lv_spinbox_set_range(obj, int32_t, int32_t)`."""
    with pytest.raises(cv.Invalid, match="Range outside allowed limits"):
        SPINBOX_SCHEMA(config)


def test_reversed_range_rejected() -> None:
    """A range_from above range_to is a config error: LVGL cannot apply it."""
    with pytest.raises(cv.Invalid):
        SPINBOX_SCHEMA(
            {"range_from": 100, "range_to": 0, "digits": 6, "decimal_places": 2}
        )


def test_valid_ranges_accepted() -> None:
    """The ranges the existing tests and examples use keep working."""
    config = SPINBOX_SCHEMA(
        {"range_from": -10, "range_to": 1000, "digits": 6, "decimal_places": 2}
    )
    scaled_to = int(config["range_to"]) * 10 ** config["decimal_places"]
    scaled_from = int(config["range_from"]) * 10 ** config["decimal_places"]
    assert INT32_MIN <= scaled_from <= scaled_to <= INT32_MAX

    # A signed range that exactly fills 32 bits once scaled is still valid
    config = SPINBOX_SCHEMA(
        {
            "range_from": -21474.83647,
            "range_to": 21474.83647,
            "digits": 10,
            "decimal_places": 5,
        }
    )
    scaled_to = int(config["range_to"]) * 10 ** config["decimal_places"]
    scaled_from = int(config["range_from"]) * 10 ** config["decimal_places"]
    assert INT32_MIN <= scaled_from <= scaled_to <= INT32_MAX

"""Regression tests for unsupported Ortho rendering options."""

import pytest

from esphome.components.lvgl_ortho import _validate_lvgl_options
from esphome.config_validation import Invalid


@pytest.mark.parametrize(
    ("options", "message"),
    [
        ({"blur_radius": 4}, "blur_radius"),
        ({"transform_rotation": 450}, "transform_rotation"),
        ({"indicators": [{"image": {"src": "needle"}}]}, "image indicators"),
    ],
)
def test_unsupported_nested_options(options, message):
    with pytest.raises(Invalid, match=message):
        _validate_lvgl_options({"lvgl": [{"widgets": [options]}]})


@pytest.mark.parametrize(
    "options",
    [
        {"blur_radius": 0},
        {"indicators": [{"line": {"width": 2}}]},
        {"image": {"src": "icon"}},
    ],
)
def test_supported_options(options):
    _validate_lvgl_options({"lvgl": [{"widgets": [options]}]})


def test_snow_rejected():
    with pytest.raises(Invalid, match="show_snow"):
        _validate_lvgl_options({"lvgl.pause": {"show_snow": True}})

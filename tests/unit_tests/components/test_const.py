"""Tests for the option names shared between components."""

import pytest

from esphome.components import const


@pytest.mark.parametrize(
    ("name", "key"),
    [
        ("CONF_FRAME_HEIGHT", "frame_height"),
        ("CONF_FRAME_WIDTH", "frame_width"),
        ("CONF_INPUT_ORDER", "input_order"),
        ("CONF_MEAN", "mean"),
        ("CONF_STD", "std"),
    ],
)
def test_image_input_option_names(name: str, key: str) -> None:
    """The names are YAML keys, so a changed value breaks user configurations."""
    assert getattr(const, name) == key

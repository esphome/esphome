"""Tests for the light type the Tuya light declares."""

from __future__ import annotations

from typing import Any

import pytest

from esphome.components import light
from esphome.components.tuya.light import CONFIG_SCHEMA

_COLOR = {"color_datapoint": 5, "color_type": "RGB"}
_COLOR_TEMPERATURE = {
    "color_temperature_datapoint": 4,
    "cold_white_color_temperature": "6500 K",
    "warm_white_color_temperature": "2700 K",
}


@pytest.mark.parametrize(
    ("datapoints", "light_type"),
    [
        ({"dimmer_datapoint": 2}, light.LightType.BRIGHTNESS_ONLY),
        ({"switch_datapoint": 1}, light.LightType.BRIGHTNESS_ONLY),
        ({"switch_datapoint": 1, **_COLOR}, light.LightType.RGB),
        (
            {"switch_datapoint": 1, **_COLOR_TEMPERATURE},
            light.LightType.BRIGHTNESS_ONLY,
        ),
        ({"dimmer_datapoint": 2, **_COLOR_TEMPERATURE}, light.LightType.RGB),
        ({"dimmer_datapoint": 2, **_COLOR, **_COLOR_TEMPERATURE}, light.LightType.RGB),
    ],
)
def test_light_type(datapoints: dict[str, Any], light_type: light.LightType) -> None:
    """The type follows the color modes get_traits() reports."""
    config = CONFIG_SCHEMA({"name": "lamp", **datapoints})

    assert light._light_type(config) == light_type

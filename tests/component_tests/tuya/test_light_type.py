"""Tests for the light type the Tuya light declares."""

from __future__ import annotations

from typing import Any

import pytest

from esphome.components import light
from esphome.components.tuya import light as tuya_light
from esphome.components.tuya.light import CONFIG_SCHEMA
from esphome.schema_extractors import SCHEMA_EXTRACT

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


def test_schema_extraction_gives_the_color_schema() -> None:
    """The language schema lists the RGB effects and every Tuya key."""
    schema = tuya_light._light_type_schema(SCHEMA_EXTRACT)

    assert schema is tuya_light._COLOR_SCHEMA
    assert {"dimmer_datapoint", "color_datapoint", "color_temperature_datapoint"} <= {
        str(key) for key in schema.schema
    }

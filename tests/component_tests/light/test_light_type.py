"""Tests for the light type that decides whether color modes and transitions are compiled in."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components import light
from esphome.const import CONF_NAME
from esphome.core import CORE


@pytest.mark.parametrize(
    ("config_file", "brightness"),
    [
        ("binary_only.yaml", False),
        ("binary_and_monochromatic.yaml", True),
        # A light without a type keeps everything compiled in
        ("binary_and_untyped.yaml", True),
    ],
)
def test_brightness_define(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    brightness: bool,
) -> None:
    """Only a build where every light is on/off only leaves the brightness code out."""
    generate_main(component_config_path(config_file))

    assert any(d.name == "USE_LIGHT_BRIGHTNESS" for d in CORE.defines) is brightness


@pytest.mark.parametrize(
    ("name", "light_type"),
    [
        ("LIGHT_SCHEMA", "<type>"),
        ("BINARY_LIGHT_SCHEMA", "BINARY"),
        ("BRIGHTNESS_ONLY_LIGHT_SCHEMA", "BRIGHTNESS_ONLY"),
        ("RGB_LIGHT_SCHEMA", "RGB"),
        ("ADDRESSABLE_LIGHT_SCHEMA", "ADDRESSABLE"),
    ],
)
def test_schema_constants_warn(
    caplog: pytest.LogCaptureFixture, name: str, light_type: str
) -> None:
    """Every schema constant points at light_schema() with its own type."""
    getattr(light, name)({CONF_NAME: "lamp"})

    assert f"Using `light.{name}` is deprecated" in caplog.text
    assert (
        f"light.light_schema(<class>, type_=light.LightType.{light_type})"
        in caplog.text
    )


def test_light_schema_does_not_warn(caplog: pytest.LogCaptureFixture) -> None:
    light.light_schema(light.LightOutput, light.LightType.BINARY)({CONF_NAME: "lamp"})

    assert "deprecated" not in caplog.text


def test_light_type_is_not_in_the_config() -> None:
    """The type stays out of the config, so the output of `esphome config` validates again."""
    config = light.light_schema(light.LightOutput, light.LightType.BINARY)(
        {"name": "lamp"}
    )

    assert not [key for key in config if key.startswith("_")]
    assert light._light_type(config) == light.LightType.BINARY

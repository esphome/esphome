"""Tests for the light type that decides whether color modes and transitions are compiled in."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components import light
from esphome.const import CONF_ID, CONF_PLATFORM
from esphome.core import CORE, ID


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


def test_light_without_type_warns(caplog: pytest.LogCaptureFixture) -> None:
    """A platform built on the bare LIGHT_SCHEMA gets the deprecation warning."""
    light._final_validate([{CONF_PLATFORM: "custom", CONF_ID: ID("lamp")}])

    assert (
        "The 'custom' light platform does not say what kind of light it is"
        in caplog.text
    )


def test_light_type_is_not_in_the_config() -> None:
    """The type stays out of the config, so the output of `esphome config` validates again."""
    config = light.BINARY_LIGHT_SCHEMA({"name": "lamp"})

    assert not [key for key in config if key.startswith("_")]
    assert light._light_type(config) == light.LightType.BINARY

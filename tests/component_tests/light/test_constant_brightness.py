"""Tests for constant_brightness of the cwww and rgbww lights: a boolean or color_temperature_priority."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.light import (
    CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY,
    CONSTANT_BRIGHTNESS_MODES,
    validate_constant_brightness,
)
from esphome.core import CORE


@pytest.mark.parametrize(
    ("value", "expected"),
    [
        (True, True),
        (False, False),
        ("yes", True),
        ("off", False),
        ("color_temperature_priority", CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY),
        ("COLOR_TEMPERATURE_PRIORITY", CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY),
    ],
)
def test_accepted_values(value: object, expected: object) -> None:
    result = validate_constant_brightness(value)
    assert result == expected
    assert result in CONSTANT_BRIGHTNESS_MODES


@pytest.mark.parametrize("value", ["sometimes", "priority"])
def test_other_values_rejected(value: str) -> None:
    with pytest.raises(
        cv.Invalid, match="Expected true, false or color_temperature_priority"
    ):
        validate_constant_brightness(value)


@pytest.mark.parametrize(
    ("output", "mode"),
    [
        ("priority_output", "COLOR_TEMPERATURE_PRIORITY"),
        ("enabled_output", "ENABLED"),
        ("plain_output", "DISABLED"),
        ("rgbww_output", "ENABLED"),
    ],
)
def test_codegen_sets_mode(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    output: str,
    mode: str,
) -> None:
    main_cpp = generate_main(component_config_path("constant_brightness.yaml"))

    assert (
        f"{output}->set_constant_brightness("
        f"light::ConstantBrightness::CONSTANT_BRIGHTNESS_{mode});" in main_cpp
    )


@pytest.mark.parametrize(
    ("config", "present"),
    [("constant_brightness.yaml", True), ("constant_brightness_plain.yaml", False)],
)
def test_define_only_when_used(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    present: bool,
) -> None:
    generate_main(component_config_path(config))

    defines = {d.name for d in CORE.defines}
    assert ("USE_LIGHT_COLOR_TEMPERATURE_PRIORITY" in defines) == present

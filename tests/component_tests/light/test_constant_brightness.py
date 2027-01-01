"""Tests for constant_brightness of the cwww and rgbww lights: a boolean or color_temperature_priority."""

from collections.abc import Callable
from contextlib import AbstractContextManager, nullcontext as does_not_raise
import math
from pathlib import Path
import re

import pytest

from esphome import config_validation as cv
from esphome.components.light import (
    CONF_COLD_TO_WARM_RATIO,
    CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY,
    CONSTANT_BRIGHTNESS_MODES,
    CONSTANT_BRIGHTNESS_SCHEMA,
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
    ("config", "expected"),
    [
        ({}, does_not_raise(1.0)),
        ({CONF_COLD_TO_WARM_RATIO: 0.01}, does_not_raise(0.01)),
        ({CONF_COLD_TO_WARM_RATIO: 1}, does_not_raise(1)),
        ({CONF_COLD_TO_WARM_RATIO: 100}, does_not_raise(100)),
        *(
            ({CONF_COLD_TO_WARM_RATIO: value}, pytest.raises(cv.Invalid))
            for value in (0, -1, 0.0099, 100.1, math.inf, -math.inf, math.nan)
        ),
    ],
)
def test_ratio_default_and_bounds(
    config: dict[str, float], expected: AbstractContextManager[float]
) -> None:
    with expected as ratio:
        assert CONSTANT_BRIGHTNESS_SCHEMA(config)[CONF_COLD_TO_WARM_RATIO] == ratio


def _relative(main_cpp: str, output: str) -> tuple[float, float] | None:
    match = re.search(
        rf"{output}->set_white_relative_brightness\(([\d.e+-]+)f, ([\d.e+-]+)f\);",
        main_cpp,
    )
    return None if match is None else (float(match[1]), float(match[2]))


@pytest.mark.parametrize(
    ("output", "mode", "relative"),
    [
        ("priority_output", "COLOR_TEMPERATURE_PRIORITY", (0.708, 1.0)),
        ("enabled_output", "ENABLED", None),  # a ratio of 1.0 is the same as none
        ("plain_output", "DISABLED", None),
        ("disabled_output", "DISABLED", (0.5, 1.0)),
        ("rgbww_output", "ENABLED", (1.0, 1.0 / 1.3)),
    ],
)
def test_codegen_sets_mode_and_relative_brightness(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    output: str,
    mode: str,
    relative: tuple[float, float] | None,
) -> None:
    main_cpp = generate_main(component_config_path("constant_brightness.yaml"))

    assert (
        f"{output}->set_constant_brightness("
        f"light::ConstantBrightness::CONSTANT_BRIGHTNESS_{mode});" in main_cpp
    )
    # The stronger channel is at 1.0
    assert _relative(main_cpp, output) == pytest.approx(relative)


@pytest.mark.parametrize(
    ("config", "define", "present"),
    [
        ("constant_brightness.yaml", "USE_LIGHT_COLOR_TEMPERATURE_PRIORITY", True),
        ("constant_brightness.yaml", "USE_LIGHT_WHITE_RELATIVE_BRIGHTNESS", True),
        (
            "constant_brightness_plain.yaml",
            "USE_LIGHT_COLOR_TEMPERATURE_PRIORITY",
            False,
        ),
        (
            "constant_brightness_plain.yaml",
            "USE_LIGHT_WHITE_RELATIVE_BRIGHTNESS",
            False,
        ),
    ],
)
def test_defines_only_when_used(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    define: str,
    present: bool,
) -> None:
    generate_main(component_config_path(config))

    assert (define in {d.name for d in CORE.defines}) == present

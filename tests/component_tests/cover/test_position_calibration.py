"""Tests for position_calibration on covers that work out their position from travel time."""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from esphome.components import cover
import esphome.config_validation as cv
from esphome.types import ConfigType


@pytest.mark.parametrize(
    ("points", "expected"),
    [
        (["10% -> 2%", "50% -> 30%"], [[0.1, 0.02], [0.5, 0.3]]),
        ("50% -> 37%", [[0.5, 0.37]]),
        (["0.25 -> 0.1"], [[0.25, 0.1]]),
    ],
)
def test_position_calibration_valid(points: list[str] | str, expected: list) -> None:
    config: ConfigType = cover.POSITION_CALIBRATION_SCHEMA(
        {cover.CONF_POSITION_CALIBRATION: points}
    )
    assert config[cover.CONF_POSITION_CALIBRATION] == expected


@pytest.mark.parametrize(
    ("points", "message", "index"),
    [
        (["50% -> 30%", "40% -> 35%"], "Each time must be later", 1),
        (["50% -> 30%", "50% -> 35%"], "Each time must be later", 1),
        (["40% -> 30%", "50% -> 30%"], "Each position must be higher", 1),
        (["40% -> 30%", "50% -> 20%"], "Each position must be higher", 1),
        (["0% -> 0%", "50% -> 30%"], "Each time must be later", 0),
        (["10% -> 0%"], "Each position must be higher", 0),
        (["50% -> 30%", "100% -> 100%"], "Each time must be later", 1),
        (["50% -> 100%"], "Each position must be higher", 0),
        # Distinct here, but the same float on the device
        (["99.999999% -> 50%"], "Each time must be later", 0),
        (["50% -> 30%", "50.000001% -> 31%"], "Each time must be later", 1),
        (["50% 30%"], "written 'time -> position'", 0),
        (["50 -> 30%"], "percent sign", 0),
        # NaN never reaches the ordering checks, where every comparison with it is false
        (["50% -> nan%"], "at least 0", 0),
        ([], "length", None),
    ],
)
def test_position_calibration_invalid(
    points: list[str], message: str, index: int | None
) -> None:
    with pytest.raises(cv.Invalid, match=message) as err:
        cover.POSITION_CALIBRATION_SCHEMA({cover.CONF_POSITION_CALIBRATION: points})
    if index is not None:
        assert err.value.path == [cover.CONF_POSITION_CALIBRATION, index]


def test_position_calibration_tables(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Each distinct calibration is one PROGMEM table that both ends complete."""
    main_cpp = generate_main(component_config_path("position_calibration.yaml"))

    tables = dict(
        re.findall(
            r"static constexpr std::array<float, 2> (\w+)\[\] PROGMEM = (\{.*?\});",
            main_cpp,
        )
    )
    assert sorted(tables.values()) == [
        "{{0.0f, 0.0f}, {0.1f, 0.02f}, {0.5f, 0.3f}, {1.0f, 1.0f}}",
        "{{0.0f, 0.0f}, {0.5f, 0.37f}, {1.0f, 1.0f}}",
    ]
    by_points = {points: name for name, points in tables.items()}
    shared = by_points["{{0.0f, 0.0f}, {0.1f, 0.02f}, {0.5f, 0.3f}, {1.0f, 1.0f}}"]
    assert f"shutter->set_position_calibration({shared});" in main_cpp
    assert f"twin_shutter->set_position_calibration({shared});" in main_cpp
    drum = by_points["{{0.0f, 0.0f}, {0.5f, 0.37f}, {1.0f, 1.0f}}"]
    assert f"drum_shutter->set_position_calibration({drum});" in main_cpp
    assert "awning->set_position_calibration(" not in main_cpp

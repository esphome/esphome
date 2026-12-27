"""The auto cleaning interval is validated and passed to the sensor in seconds."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.sensirion_common import auto_cleaning_interval
import esphome.config_validation as cv

HERE = Path(__file__).parent


@pytest.mark.parametrize(
    ("value", "expected"),
    [
        ("7d", 604800),
        ("604800s", 604800),
        ("604800000ms", 604800),
        ("60000ms", 60),
        ("1000ms", 1),
        ("1000000us", 1),
        ("90min", 5400),
        ("0s", 0),
        ("never", 0),
        ("NEVER", 0),
    ],
)
def test_auto_cleaning_interval_in_seconds(value: str, expected: int) -> None:
    assert auto_cleaning_interval(value) == expected


@pytest.mark.parametrize("value", ["500ms", "1500ms", "1.5s", "1000001us", "-1s"])
def test_auto_cleaning_interval_rejects_invalid(value: str) -> None:
    with pytest.raises(cv.Invalid):
        auto_cleaning_interval(value)


@pytest.mark.parametrize("platform", ["sen5x", "sps30"])
def test_auto_cleaning_interval_codegen(
    generate_main: Callable[[str | Path], str], platform: str
) -> None:
    main_cpp = generate_main(HERE / f"test_{platform}.yaml")
    assert "week->set_auto_cleaning_interval(604800);" in main_cpp
    assert "ninety_minutes->set_auto_cleaning_interval(5400);" in main_cpp
    assert "never_clean->set_auto_cleaning_interval(0);" in main_cpp
    assert "default_interval->set_auto_cleaning_interval(" not in main_cpp

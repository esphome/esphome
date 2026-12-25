"""The auto cleaning interval is passed to the sensor in seconds."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.sen5x.sensor import auto_cleaning_interval
import esphome.config_validation as cv


def test_sen5x_auto_cleaning_interval_in_seconds(
    generate_main: Callable[[str | Path], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/sen5x/test_sen5x.yaml")
    assert "week->set_auto_cleaning_interval(604800);" in main_cpp
    assert "seconds->set_auto_cleaning_interval(604800);" in main_cpp
    assert "ninety_minutes->set_auto_cleaning_interval(5400);" in main_cpp
    assert "never_clean->set_auto_cleaning_interval(0);" in main_cpp
    assert "default_interval->set_auto_cleaning_interval(" not in main_cpp


def test_sen5x_auto_cleaning_interval_rejects_sub_second() -> None:
    with pytest.raises(cv.Invalid):
        auto_cleaning_interval("500ms")

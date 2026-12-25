"""The auto cleaning interval is passed to the sensor in seconds."""

from collections.abc import Callable
from pathlib import Path


def test_sps30_auto_cleaning_interval_in_seconds(
    generate_main: Callable[[str | Path], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/sps30/test_sps30.yaml")
    assert "week->set_auto_cleaning_interval(604800);" in main_cpp
    assert "seconds->set_auto_cleaning_interval(604800);" in main_cpp
    assert "ninety_minutes->set_auto_cleaning_interval(5400);" in main_cpp
    assert "default_interval->set_auto_cleaning_interval(" not in main_cpp

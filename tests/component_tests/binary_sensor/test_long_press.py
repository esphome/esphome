"""Tests for the on_long_press and on_short_click codegen."""

from collections.abc import Callable
from pathlib import Path
import re
from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components import binary_sensor
from tests.component_tests.helpers import function_body


def test_long_press_tracker(generate_main: Callable[[str | Path], str]) -> None:
    """One tracker per sensor, shared with on_multi_click, and one PROGMEM entry for the press triggers."""
    main_cpp = generate_main("tests/component_tests/binary_sensor/test_long_press.yaml")

    trackers = dict(
        re.findall(
            r"new\((\w+)\) binary_sensor::PressTracker\((\w+)(?:, \w+, \w+, \d+)?\);",
            main_cpp,
        )
    )
    assert sorted(trackers.values()) == ["button_a", "button_b"]
    assert "binary_sensor::PressTracker(button_a);" in main_cpp
    assert re.search(
        r"binary_sensor::PressTracker\(button_b, button_b_multi_clicks, \w+, 1\);",
        main_cpp,
    )

    entries = re.findall(
        r"binary_sensor::LongPressAutomation (\w+)\[\] PROGMEM = \{binary_sensor::LongPressAutomation\{"
        r"\s*\.long_press = (\w+),\s*\.short_click = (\w+),"
        r"\s*\.long_press_length = (\d+),\s*\.short_click_length = (\d+),",
        main_cpp,
    )
    assert [(name, length, short) for name, _, _, length, short in entries] == [
        ("button_a_long_press", "1500", "50"),
        ("button_b_long_press", "1000", "0"),
    ]
    (_, a_long, a_short, _, _), (_, b_long, b_short, _, _) = entries
    assert b_short == "nullptr"
    for function, message in (
        (a_long, "a long"),
        (a_short, "a short"),
        (b_long, "b long"),
    ):
        assert f'"{message}"' in function_body(main_cpp, function)
    for tracker, sensor in trackers.items():
        assert f"{tracker}->set_long_press({sensor}_long_press);" in main_cpp


def _press_config(**triggers: Any) -> dict[str, Any]:
    return {"id": "button", "name": "Button", **triggers}


@pytest.mark.parametrize(
    ("config", "message"),
    [
        (
            _press_config(
                on_long_press=[
                    {"then": [{"logger.log": "1s"}]},
                    {"min_length": "5s", "then": [{"logger.log": "5s"}]},
                ]
            ),
            "This trigger allows only a single automation",
        ),
        (
            _press_config(
                on_long_press=[{"then": [{"logger.log": "long"}]}],
                on_short_click=[
                    {"then": [{"logger.log": "short"}]},
                    {"then": [{"logger.log": "short again"}]},
                ],
            ),
            "This trigger allows only a single automation",
        ),
        (
            _press_config(on_short_click=[{"then": [{"logger.log": "short"}]}]),
            "on_short_click needs on_long_press",
        ),
        (
            _press_config(
                on_long_press={"then": [{"logger.log": "long"}]},
                on_short_click={"min_length": "1s", "then": [{"logger.log": "short"}]},
            ),
            "on_short_click min_length must be shorter than on_long_press min_length",
        ),
    ],
)
def test_press_trigger_errors(config: dict[str, Any], message: str) -> None:
    """A second on_long_press or on_short_click, or on_short_click alone, is a config error."""
    schema = binary_sensor.binary_sensor_schema(binary_sensor.BinarySensor)
    with pytest.raises(cv.Invalid, match=message):
        schema(config)


def test_empty_multi_click_list_builds_no_tracker() -> None:
    """`on_multi_click: []` is valid and must not declare a tracker that nothing compiles in."""
    schema = binary_sensor.binary_sensor_schema(binary_sensor.BinarySensor)
    config = schema(_press_config(on_multi_click=[]))
    assert binary_sensor.CONF_PRESS_TRACKER_ID not in config

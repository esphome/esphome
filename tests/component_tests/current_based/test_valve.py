"""Configuration validation tests for the current_based valve."""

from collections.abc import Callable
from pathlib import Path
from typing import Any

import pytest

from esphome.components import switch  # noqa: F401  (registers its actions)
from esphome.components.current_based.valve import CONFIG_SCHEMA
import esphome.config_validation as cv
from esphome.core import CORE
from esphome.types import ConfigType


def _validate(**options: Any) -> ConfigType:
    return CONFIG_SCHEMA(
        {
            "name": "Mixer",
            "open_sensor": "open_current",
            "open_moving_current_threshold": 0.05,
            "open_duration": "120s",
            "open_action": [],
            "close_sensor": "close_current",
            "close_moving_current_threshold": 0.05,
            "close_duration": "100s",
            "close_action": [],
            "stop_action": [],
            **options,
        }
    )


def test_defaults() -> None:
    config = _validate()
    assert config["obstacle_rollback"] == 0
    assert config["direction_change_wait_time"].total_milliseconds == 300
    assert config["start_sensing_delay"].total_milliseconds == 500
    assert config["sensor_timeout"].total_milliseconds == 5000


@pytest.mark.parametrize(
    ("options", "expected_ms"),
    [
        # 1.5 times the longer run time
        ({}, 180000),
        ({"close_duration": "200s"}, 300000),
        # A fast valve: time for start_sensing_delay and sensor_timeout after the run
        ({"open_duration": "2s", "close_duration": "3s"}, 8500),
        (
            {
                "open_duration": "3s",
                "close_duration": "3s",
                "start_sensing_delay": "1s",
                "sensor_timeout": "2s",
            },
            6000,
        ),
        ({"max_duration": "121s"}, 121000),
    ],
)
def test_max_duration(options: dict[str, Any], expected_ms: int) -> None:
    assert _validate(**options)["max_duration"].total_milliseconds == expected_ms


@pytest.mark.parametrize(
    ("options", "message"),
    [
        (
            {"open_obstacle_current_threshold": 0.05},
            "'open_obstacle_current_threshold' must be greater",
        ),
        (
            {"close_obstacle_current_threshold": 0.04},
            "'close_obstacle_current_threshold' must be greater",
        ),
        ({"obstacle_rollback": "10%"}, "'obstacle_rollback' needs an obstacle"),
        ({"open_moving_current_threshold": 0}, "open_moving_current_threshold"),
        ({"max_duration": "120s"}, "'max_duration' must be longer"),
        (
            {"start_sensing_delay": "200s", "max_duration": "200s"},
            "'max_duration' must be longer than .* and 'start_sensing_delay'",
        ),
        ({"open_duration": "99ms"}, "open_duration"),
        ({"close_duration": "99ms"}, "close_duration"),
        ({"sensor_timeout": "99ms"}, "sensor_timeout"),
        ({"close_sensor": "open_current"}, "One sensor for both directions"),
        (
            {"malfunction_detection": False, "malfunction_action": []},
            "'malfunction_action' never runs",
        ),
        (
            {"open_action": [{"delay": "300ms"}, {"delay": "200ms"}]},
            "'open_action' must be shorter than 'start_sensing_delay'",
        ),
        (
            {
                "open_action": [
                    {"switch.turn_off": "close_relay"},
                    {"delay": "1s"},
                    {"switch.turn_on": "open_relay"},
                ]
            },
            "'open_action' must be shorter than 'start_sensing_delay'",
        ),
        (
            {"close_action": [{"delay": "1s"}]},
            "'close_action' must be shorter than 'start_sensing_delay'",
        ),
        (
            {"stop_action": [{"delay": "300ms"}]},
            "'stop_action' must be shorter than 'direction_change_wait_time', because the motor may start or stop only after them",
        ),
    ],
)
def test_invalid(options: dict[str, Any], message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        _validate(**options)


def test_short_delays_are_valid() -> None:
    _validate(
        open_action=[{"delay": "499ms"}],
        close_action=[{"delay": "499ms"}],
        stop_action=[{"delay": "299ms"}],
    )


def test_delay_after_the_start_is_valid() -> None:
    """The motor already runs: a pulse, or a switch-off as a second safeguard."""
    _validate(
        open_action=[
            {"switch.turn_off": "close_relay"},
            {"delay": "100ms"},
            {"switch.turn_on": "open_relay"},
            {"delay": "200s"},
            {"switch.turn_off": "open_relay"},
        ]
    )


@pytest.mark.parametrize("direction", ["open", "close"])
def test_rollback_with_one_obstacle_threshold(direction: str) -> None:
    config = _validate(
        obstacle_rollback="10%", **{f"{direction}_obstacle_current_threshold": 1}
    )
    assert config["obstacle_rollback"] == pytest.approx(0.1)


def test_one_sensor_without_malfunction_detection() -> None:
    _validate(close_sensor="open_current", malfunction_detection=False)


def test_shortest_sensor_timeout() -> None:
    config = _validate(sensor_timeout="100ms")
    assert config["sensor_timeout"].total_milliseconds == 100


def test_actions_are_stoppable(generate_defines: Callable[[str], set[str]]) -> None:
    """A stop inside an action must end it before a later step switches the motor on."""
    config = (
        Path(__file__).parents[2]
        / "components/current_based/test-valve-only.esp8266-ard.yaml"
    ).read_text(encoding="utf-8")
    config = config.replace("name: Minimal Valve", "id: valve_id")
    # An action without a step that can send a command needs no stop checks
    config = config.replace(
        "- logger.log:", "- valve.stop: valve_id\n      - logger.log:"
    )
    generate_defines(config)
    generated = CORE.cpp_global_section + CORE.cpp_main_section
    assert generated.count("trigger_target_stoppable<") == 3

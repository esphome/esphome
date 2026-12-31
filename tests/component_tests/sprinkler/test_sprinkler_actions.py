"""Tests for the sprinkler action codegen."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.sprinkler import (
    CONF_VALVE_MINIMUM_RUN_DURATION,
    CONF_VALVE_SWITCH_ID,
    CONF_VALVES,
    validate_sprinkler,
)
import esphome.config_validation as cv
from esphome.const import CONF_RUN_DURATION


def test_sprinkler_actions_call_the_controller(
    generate_main: Callable[[str | Path], str],
) -> None:
    """start_single_valve passes 0 (the valve's own run duration) when none is set; shutdown and
    resume_or_start_full_cycle call the controller directly."""
    main_cpp = generate_main(
        "tests/component_tests/sprinkler/test_sprinkler_actions.yaml"
    )

    assert "::ctrl->start_single_valve(1, 0);" in main_cpp
    assert "::ctrl->start_single_valve(0, 600);" in main_cpp
    assert "::ctrl->shutdown();" in main_cpp
    assert "::ctrl->resume_or_start_full_cycle();" in main_cpp


def test_valve_minimum_run_duration_is_set(
    generate_main: Callable[[str | Path], str],
) -> None:
    """The controller is given the minimum run duration in seconds."""
    main_cpp = generate_main(
        "tests/component_tests/sprinkler/test_sprinkler_actions.yaml"
    )

    assert "ctrl->set_valve_minimum_run_duration(10);" in main_cpp


def test_run_duration_below_minimum_is_rejected() -> None:
    """A fixed run duration shorter than the minimum is a configuration error."""
    config = [
        {
            CONF_VALVE_MINIMUM_RUN_DURATION: cv.positive_time_period_seconds("30s"),
            CONF_VALVES: [
                {
                    CONF_RUN_DURATION: cv.positive_time_period_seconds("10s"),
                    CONF_VALVE_SWITCH_ID: "valve_switch",
                }
            ],
        }
    ]

    with pytest.raises(cv.Invalid, match="must not be less than"):
        validate_sprinkler(config)

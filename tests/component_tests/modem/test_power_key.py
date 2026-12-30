"""Tests for the modem power key timings and code generation."""

from collections.abc import Callable
from pathlib import Path

import pytest
from voluptuous import Invalid

from esphome import config_validation as cv
from esphome.components.modem import (
    CONF_BOOT_TIME,
    CONF_POWER_KEY,
    CONF_SWITCH_OFF_TIME,
    CONF_SWITCH_ON_TIME,
    MODEM_MODELS,
    POWER_KEY_TIMINGS,
    _power_key_timings,
    _validate_boot_time,
)
from esphome.const import CONF_MODEL, CONF_PIN


def _ms(value: str) -> cv.TimePeriodMilliseconds:
    return cv.positive_time_period_milliseconds(value)


def _config(model: str, **times: str) -> dict:
    power_key = {CONF_PIN: 32} | {key: _ms(t) for key, t in times.items()}
    return {CONF_MODEL: model, CONF_POWER_KEY: power_key}


@pytest.mark.parametrize(
    ("config_file", "expected_args"),
    [
        ("power_key_model.yaml", ", 1000, 2000, 5000);"),
        ("power_key_generic.yaml", ", 150, 3000, 12000);"),
    ],
)
def test_timings_reach_the_setter(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    expected_args: str,
) -> None:
    main_cpp = generate_main(component_config_path(config_file))

    assert "set_power_key(" in main_cpp
    assert expected_args in main_cpp


def test_no_power_key_no_setter(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("no_power_key.yaml"))

    assert "set_power_key(" not in main_cpp


def test_no_power_key_is_left_alone() -> None:
    assert _power_key_timings({CONF_MODEL: "GENERIC"}) == {CONF_MODEL: "GENERIC"}


@pytest.mark.parametrize(
    ("config", "expected"),
    [
        (
            _config("SIM7600", boot_time="20s"),
            ("500ms", "3s", "20s"),
        ),
        (_config("SIM7670"), ("100ms", "3s", "15s")),
        (
            _config("SIM7070", switch_on_time="200ms"),
            ("200ms", "2s", "5s"),
        ),
        (
            _config(
                "SIM7070",
                switch_on_time="200ms",
                switch_off_time="1200ms",
            ),
            ("200ms", "1200ms", "5s"),
        ),
    ],
    ids=["fills_missing", "sim7670_a7670_guide", "shorter_press", "hold_at_minimum"],
)
def test_model_timings_fill_what_is_missing(
    config: dict, expected: tuple[str, str, str]
) -> None:
    power_key = _power_key_timings(config)[CONF_POWER_KEY]

    assert (
        power_key[CONF_SWITCH_ON_TIME],
        power_key[CONF_SWITCH_OFF_TIME],
        power_key[CONF_BOOT_TIME],
    ) == tuple(_ms(value) for value in expected)


@pytest.mark.parametrize(
    ("config", "match"),
    [
        (
            _config(
                "GENERIC",
                switch_on_time="100ms",
                switch_off_time="3s",
            ),
            "no known power key timings",
        ),
        (
            _config(
                "GENERIC",
                switch_on_time="3s",
                switch_off_time="2s",
                boot_time="5s",
            ),
            "must be shorter than switch_off_time",
        ),
        (
            _config("SIM7070", switch_on_time="1500ms"),
            "SIM7070's shortest hold that switches it off",
        ),
        (
            _config(
                "SIM7070",
                switch_on_time="200ms",
                switch_off_time="1199ms",
            ),
            "switch_off_time must be at least 1200ms",
        ),
    ],
    ids=[
        "generic_needs_all_three",
        "press_shorter_than_hold",
        "press_below_model_minimum",
        "hold_below_model_minimum",
    ],
)
def test_invalid_timings_are_refused(config: dict, match: str) -> None:
    with pytest.raises(Invalid, match=match):
        _power_key_timings(config)


@pytest.mark.parametrize("model", sorted(POWER_KEY_TIMINGS))
def test_model_timings_are_valid(model: str) -> None:
    assert model in MODEM_MODELS
    switch_on, switch_off, boot, switch_off_minimum = (
        _ms(value) for value in POWER_KEY_TIMINGS[model]
    )
    assert _ms("10ms") <= switch_on < switch_off_minimum <= switch_off <= _ms("10s")
    assert boot <= _ms("60s")


@pytest.mark.parametrize("boot_time", ["1s", "60s"])
def test_boot_time_in_range(boot_time: str) -> None:
    assert _validate_boot_time(boot_time) == _ms(boot_time)


def test_boot_time_below_a_second_is_refused() -> None:
    with pytest.raises(Invalid, match="must be at least"):
        _validate_boot_time("999ms")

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


def test_model_timings_reach_the_setter(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A bare pin takes the model's times from its hardware design guide."""
    main_cpp = generate_main(component_config_path("power_key_model.yaml"))

    assert "set_power_key(" in main_cpp
    assert ", 1000, 2000, 5000);" in main_cpp


def test_configured_timings_reach_the_setter(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A model without known timings takes the configured ones."""
    main_cpp = generate_main(component_config_path("power_key_generic.yaml"))

    assert ", 150, 3000, 12000);" in main_cpp


def test_no_power_key_no_setter(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("no_power_key.yaml"))

    assert "set_power_key(" not in main_cpp


def test_model_timings_fill_only_what_is_missing() -> None:
    config = {
        CONF_MODEL: "SIM7600",
        CONF_POWER_KEY: {CONF_PIN: 32, CONF_BOOT_TIME: _ms("20s")},
    }

    power_key = _power_key_timings(config)[CONF_POWER_KEY]

    assert power_key[CONF_SWITCH_ON_TIME] == _ms("500ms")
    assert power_key[CONF_SWITCH_OFF_TIME] == _ms("3s")
    assert power_key[CONF_BOOT_TIME] == _ms("20s")


def test_model_without_timings_needs_all_three() -> None:
    config = {
        CONF_MODEL: "GENERIC",
        CONF_POWER_KEY: {
            CONF_PIN: 32,
            CONF_SWITCH_ON_TIME: _ms("100ms"),
            CONF_SWITCH_OFF_TIME: _ms("3s"),
        },
    }

    with pytest.raises(Invalid, match="no known power key timings"):
        _power_key_timings(config)


def test_press_must_be_shorter_than_the_hold() -> None:
    config = {
        CONF_MODEL: "GENERIC",
        CONF_POWER_KEY: {
            CONF_PIN: 32,
            CONF_SWITCH_ON_TIME: _ms("3s"),
            CONF_SWITCH_OFF_TIME: _ms("2s"),
            CONF_BOOT_TIME: _ms("5s"),
        },
    }

    with pytest.raises(Invalid, match="must be shorter than switch_off_time"):
        _power_key_timings(config)


def test_no_power_key_is_left_alone() -> None:
    config = {CONF_MODEL: "GENERIC"}

    assert _power_key_timings(config) == {CONF_MODEL: "GENERIC"}


def test_press_must_stay_below_the_models_switch_off_minimum() -> None:
    """The SIM7070 switches off after 1.2 s, even with a longer configured hold."""
    config = {
        CONF_MODEL: "SIM7070",
        CONF_POWER_KEY: {CONF_PIN: 32, CONF_SWITCH_ON_TIME: _ms("1500ms")},
    }

    with pytest.raises(Invalid, match="SIM7070's shortest hold that switches it off"):
        _power_key_timings(config)


def test_a_shorter_press_than_the_default_is_accepted() -> None:
    config = {
        CONF_MODEL: "SIM7070",
        CONF_POWER_KEY: {CONF_PIN: 32, CONF_SWITCH_ON_TIME: _ms("200ms")},
    }

    assert _power_key_timings(config)[CONF_POWER_KEY][CONF_SWITCH_ON_TIME] == _ms(
        "200ms"
    )


@pytest.mark.parametrize("model", sorted(POWER_KEY_TIMINGS))
def test_model_timings_are_valid(model: str) -> None:
    """Each model's press switches it on without switching it off, within the schema's ranges."""
    assert model in MODEM_MODELS
    switch_on, switch_off, boot, switch_off_minimum = (
        _ms(value) for value in POWER_KEY_TIMINGS[model]
    )
    assert _ms("10ms") <= switch_on < switch_off_minimum <= switch_off <= _ms("10s")
    assert boot <= _ms("60s")


def test_sim7670_takes_the_a7670_guides_times() -> None:
    config = {CONF_MODEL: "SIM7670", CONF_POWER_KEY: {CONF_PIN: 32}}

    power_key = _power_key_timings(config)[CONF_POWER_KEY]

    assert power_key[CONF_SWITCH_ON_TIME] == _ms("100ms")
    assert power_key[CONF_SWITCH_OFF_TIME] == _ms("3s")
    assert power_key[CONF_BOOT_TIME] == _ms("15s")


@pytest.mark.parametrize(
    ("boot_time", "valid"), [("999ms", False), ("1s", True), ("60s", True)]
)
def test_boot_time_range(boot_time: str, valid: bool) -> None:
    """A boot wait under a second would send bytes to a modem that is still booting."""
    if valid:
        assert _validate_boot_time(boot_time) == _ms(boot_time)
    else:
        with pytest.raises(Invalid, match="must be at least"):
            _validate_boot_time(boot_time)


def _sim7070_hold(switch_off_time: str) -> dict:
    return {
        CONF_MODEL: "SIM7070",
        CONF_POWER_KEY: {
            CONF_PIN: 32,
            CONF_SWITCH_ON_TIME: _ms("200ms"),
            CONF_SWITCH_OFF_TIME: _ms(switch_off_time),
        },
    }


def test_hold_below_the_models_switch_off_minimum_is_refused() -> None:
    """A hold shorter than the SIM7070's 1.2 s never switches off a hung modem."""
    with pytest.raises(Invalid, match="switch_off_time must be at least 1200ms"):
        _power_key_timings(_sim7070_hold("1199ms"))


def test_hold_at_the_models_switch_off_minimum_is_accepted() -> None:
    power_key = _power_key_timings(_sim7070_hold("1200ms"))[CONF_POWER_KEY]

    assert power_key[CONF_SWITCH_OFF_TIME] == _ms("1200ms")

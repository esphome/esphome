"""Tests for the values that the lr1110 code generation works out."""

import pytest

from esphome.components.const import (
    CONF_BANDWIDTH,
    CONF_CODING_RATE,
    CONF_CRC_ENABLE,
    CONF_PA_POWER,
    CONF_PREAMBLE_SIZE,
    CONF_SPREADING_FACTOR,
)
from esphome.components.lr1110 import (
    CONF_RF_SWITCH,
    CONF_TX,
    CONF_TX_HP,
    airtime_ms,
    low_data_rate,
    validate_rf_switch,
    validate_transmit_timeout,
)
import esphome.config_validation as cv
from esphome.types import ConfigType


def _config(spreading_factor: int, **changes: int | str) -> ConfigType:
    return {
        CONF_BANDWIDTH: "125_0kHz",
        CONF_CODING_RATE: "CR_4_5",
        CONF_CRC_ENABLE: True,
        CONF_PREAMBLE_SIZE: 8,
        CONF_SPREADING_FACTOR: spreading_factor,
    } | changes


@pytest.mark.parametrize(
    ("spreading_factor", "bandwidth", "expected"),
    [(10, 125000, False), (11, 125000, True), (11, 250000, False), (12, 250000, True)],
)
def test_low_data_rate(spreading_factor: int, bandwidth: int, expected: bool) -> None:
    """Needed for symbols of 16 ms and longer."""
    assert low_data_rate(spreading_factor, bandwidth) is expected


@pytest.mark.parametrize(
    ("spreading_factor", "length", "expected"),
    [(7, 12, 41.216), (7, 255, 399.616), (12, 255, 9019.392)],
)
def test_airtime(spreading_factor: int, length: int, expected: float) -> None:
    assert airtime_ms(_config(spreading_factor), length) == pytest.approx(expected)


def test_transmit_timeout_fits_the_radio() -> None:
    """The radio cannot count longer than 512 s."""
    slow = _config(12, bandwidth="62_5kHz")
    assert validate_transmit_timeout(slow) is slow
    with pytest.raises(cv.Invalid, match="longer than the radio allows"):
        validate_transmit_timeout(slow | {CONF_PREAMBLE_SIZE: 8192})


@pytest.mark.parametrize(
    ("pa_power", "used", "other"),
    [(14, CONF_TX, CONF_TX_HP), (15, CONF_TX_HP, CONF_TX)],
)
def test_rf_switch_needs_the_mode_for_sending(
    pa_power: int, used: str, other: str
) -> None:
    """Which amplifier sends depends on the power; an empty list is a valid setting."""
    config: ConfigType = {CONF_PA_POWER: pa_power}
    assert validate_rf_switch(config) is config
    config[CONF_RF_SWITCH] = {used: []}
    assert validate_rf_switch(config) is config
    config[CONF_RF_SWITCH] = {other: ["DIO5"]}
    with pytest.raises(cv.Invalid, match=f"'{used}' is required"):
        validate_rf_switch(config)

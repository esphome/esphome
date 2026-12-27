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
    CONF_RX,
    CONF_TX,
    CONF_TX_HP,
    airtime_ms,
    low_data_rate,
    rf_switch_params,
    transmit_timeout_steps,
    validate_irq_pin,
    validate_rf_switch,
    validate_transmit_timeout,
)
import esphome.config_validation as cv
from esphome.const import CONF_IRQ_PIN, CONF_NUMBER, PlatformFramework
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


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


def test_transmit_timeout_steps() -> None:
    """A fifth more than the longest packet, plus 50 ms, in steps of 1/32768 s."""
    # ceil(399.616 * 1.2) + 50 = 530 ms
    assert transmit_timeout_steps(_config(7)) == 530 * 32768 // 1000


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
    config[CONF_RF_SWITCH] = {CONF_RX: [], used: []}
    assert validate_rf_switch(config) is config
    config[CONF_RF_SWITCH] = {CONF_RX: [], other: ["DIO5"]}
    with pytest.raises(cv.Invalid, match=f"'{used}' is required"):
        validate_rf_switch(config)


@pytest.mark.parametrize("pa_power", [14, 15])
def test_rf_switch_needs_the_mode_for_receiving(pa_power: int) -> None:
    """A receiving node with no levels for rx could be deaf without a warning."""
    config: ConfigType = {
        CONF_PA_POWER: pa_power,
        CONF_RF_SWITCH: {CONF_TX: [], CONF_TX_HP: []},
    }
    with pytest.raises(cv.Invalid, match=f"'{CONF_RX}' is required"):
        validate_rf_switch(config)


@pytest.mark.parametrize(
    ("rf_switch", "expected"),
    [
        ({}, [0, 0, 0, 0, 0, 0, 0, 0]),
        ({CONF_TX: []}, [0, 0, 0, 0, 0, 0, 0, 0]),
        (
            {
                "rx": ["DIO5", "DIO8"],
                CONF_TX: ["DIO5", "DIO6", "DIO8"],
                CONF_TX_HP: ["DIO6", "DIO8"],
                "gnss": ["DIO7"],
                "wifi_scan": ["DIO10", "DIO10"],
            },
            [0x1F, 0x00, 0x09, 0x0B, 0x0A, 0x00, 0x04, 0x10],
        ),
    ],
)
def test_rf_switch_params(rf_switch: ConfigType, expected: list[int]) -> None:
    """The outputs used, then the levels per mode with an empty 2.4 GHz slot."""
    assert rf_switch_params(rf_switch) == expected


def test_irq_pin_gpio16_refused_on_esp8266(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """GPIO16 of the ESP8266 has no interrupt."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    with pytest.raises(cv.Invalid, match="GPIO16 has no interrupt"):
        validate_irq_pin({CONF_IRQ_PIN: {CONF_NUMBER: 16}})


@pytest.mark.parametrize(
    ("platform", "pin"),
    [(PlatformFramework.ESP8266_ARDUINO, 5), (PlatformFramework.ESP32_IDF, 16)],
)
def test_irq_pin_with_an_interrupt_accepted(
    set_core_config: SetCoreConfigCallable, platform: PlatformFramework, pin: int
) -> None:
    set_core_config(platform)
    config: ConfigType = {CONF_IRQ_PIN: {CONF_NUMBER: pin}}
    assert validate_irq_pin(config) is config

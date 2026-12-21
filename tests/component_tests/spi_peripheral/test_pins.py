"""Tests for spi_peripheral's pin validation."""

from collections.abc import Callable

import pytest

from esphome import config_validation as cv
from esphome.components import spi_peripheral
from esphome.components.const import CONF_HOLD_STATE
from esphome.const import (
    CONF_INPUT,
    CONF_INVERTED,
    CONF_MODE,
    CONF_NUMBER,
    CONF_OPEN_DRAIN,
    CONF_OUTPUT,
    CONF_PULLDOWN,
    CONF_PULLUP,
)


@pytest.mark.parametrize("inverted", [False, None])
def test_pin_without_inversion_is_accepted(inverted: bool | None) -> None:
    pin = (
        {CONF_NUMBER: 5}
        if inverted is None
        else {CONF_NUMBER: 5, CONF_INVERTED: inverted}
    )
    assert spi_peripheral._not_inverted(pin) == pin


def test_inverted_pin_is_rejected() -> None:
    with pytest.raises(cv.Invalid, match="cannot be inverted"):
        spi_peripheral._not_inverted({CONF_NUMBER: 5, CONF_INVERTED: True})


def _data_pin_config(output: bool) -> dict:
    return {
        CONF_NUMBER: 5,
        CONF_MODE: {CONF_INPUT: not output, CONF_OUTPUT: output},
    }


def test_output_data_pin_is_accepted() -> None:
    pin = _data_pin_config(output=True)
    assert spi_peripheral._data_pin(pin) == pin


def test_input_pin_is_accepted() -> None:
    pin = _data_pin_config(output=False)
    assert spi_peripheral._input_pin(pin) == pin


def test_input_pin_with_output_is_rejected() -> None:
    with pytest.raises(cv.Invalid, match="cannot be an output"):
        spi_peripheral._input_pin(_data_pin_config(output=True))


def test_data_pin_without_output_is_rejected() -> None:
    with pytest.raises(cv.Invalid, match="must be able to drive the line"):
        spi_peripheral._data_pin(_data_pin_config(output=False))


@pytest.mark.parametrize(
    ("value", "expected"),
    [(0, "0"), ("2", "2"), ("mode3", "MODE3"), ("MODE1", "MODE1")],
)
def test_spi_mode_accepts_numbers_and_names(value: int | str, expected: str) -> None:
    assert cv.enum(spi_peripheral.SPI_MODE_OPTIONS, upper=True)(value) == expected


@pytest.mark.parametrize("flag", [CONF_PULLUP, CONF_PULLDOWN, CONF_OPEN_DRAIN])
def test_data_pin_with_a_flag_the_driver_ignores_is_rejected(flag: str) -> None:
    pin = _data_pin_config(output=True)
    pin[CONF_MODE][flag] = True
    with pytest.raises(cv.Invalid, match=f"would ignore '{flag}'"):
        spi_peripheral._data_pin(pin)


@pytest.mark.parametrize(
    ("validator", "output"),
    [(spi_peripheral._data_pin, True), (spi_peripheral._input_pin, False)],
)
def test_pin_with_hold_state_is_rejected(
    validator: Callable[[dict], dict], output: bool
) -> None:
    pin = _data_pin_config(output=output)
    pin[CONF_HOLD_STATE] = True
    with pytest.raises(cv.Invalid, match=f"would ignore '{CONF_HOLD_STATE}'"):
        validator(pin)

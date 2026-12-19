"""Tests for spi_peripheral's pin validation."""

import pytest

from esphome import config_validation as cv
from esphome.components import spi_peripheral
from esphome.const import CONF_INVERTED, CONF_NUMBER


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

"""Tests for the ade7953_base PGA gain options."""

import pytest

from esphome.components.ade7953_base import (
    ADE7953_CONFIG_SCHEMA,
    CONF_CURRENT_PGA_GAIN_A,
    CONF_CURRENT_PGA_GAIN_B,
    CONF_VOLTAGE_PGA_GAIN,
)
import esphome.config_validation as cv


def test_current_a_accepts_22x() -> None:
    config = ADE7953_CONFIG_SCHEMA({CONF_CURRENT_PGA_GAIN_A: "22x"})
    assert config[CONF_CURRENT_PGA_GAIN_A] == "22x"


# The gain of 22 exists on current channel A only; the voltage and
# current B channels go up to 16
@pytest.mark.parametrize("key", [CONF_VOLTAGE_PGA_GAIN, CONF_CURRENT_PGA_GAIN_B])
def test_22x_rejected_off_current_a(key: str) -> None:
    with pytest.raises(cv.Invalid):
        ADE7953_CONFIG_SCHEMA({key: "22x"})


@pytest.mark.parametrize("key", [CONF_VOLTAGE_PGA_GAIN, CONF_CURRENT_PGA_GAIN_B])
def test_16x_accepted_off_current_a(key: str) -> None:
    config = ADE7953_CONFIG_SCHEMA({key: "16x"})
    assert config[key] == "16x"

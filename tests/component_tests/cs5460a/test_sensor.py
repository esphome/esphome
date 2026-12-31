"""Tests for the cs5460a scaling worked out from the configuration."""

import pytest

from esphome.components.cs5460a.sensor import (
    CONF_CURRENT_GAIN,
    CONF_PGA_GAIN,
    CONF_PULSE_ENERGY,
    CONF_SAMPLES,
    _scaling,
)
from esphome.const import CONF_VOLTAGE_GAIN


# DS487F5 3.6: the current channel full scale is 250 mV with the 10x PGA and 50 mV with the 50x PGA,
# the voltage channel is always 250 mV. With 1 mV/A and 1 mV/V, half of full scale in IRMS and VRMS
# reads 125 A or 25 A and 125 V; an Energy register of 0x1F4000 over 4000 samples is a quarter of
# full-scale power; the PULSE_RATE register is the full-scale EOUT rate in 1/32 Hz for 10 Wh pulses.
@pytest.mark.parametrize(
    ("pga_gain", "current", "power", "pulse_rate"),
    [
        ("10X", 125.0, 15625.0, 56),
        ("50X", 25.0, 3125.0, 11),
    ],
)
def test_scaling_uses_full_scale_of_pga(
    pga_gain: str, current: float, power: float, pulse_rate: int
) -> None:
    current_multiplier, voltage_multiplier, power_multiplier, rate = _scaling(
        {
            CONF_PGA_GAIN: pga_gain,
            CONF_CURRENT_GAIN: 0.001,
            CONF_VOLTAGE_GAIN: 0.001,
            CONF_SAMPLES: 4000,
            CONF_PULSE_ENERGY: 10.0,
        }
    )
    assert 0x800000 * current_multiplier == pytest.approx(current)
    assert 0x800000 * voltage_multiplier == pytest.approx(125.0)
    assert 0x1F4000 * power_multiplier == pytest.approx(power)
    assert rate == pulse_rate


def test_negative_current_gain_flips_only_power() -> None:
    config = {
        CONF_PGA_GAIN: "50X",
        CONF_CURRENT_GAIN: 0.001,
        CONF_VOLTAGE_GAIN: 0.001,
        CONF_SAMPLES: 4000,
        CONF_PULSE_ENERGY: 10.0,
    }
    current, voltage, power, rate = _scaling(config)
    assert _scaling({**config, CONF_CURRENT_GAIN: -0.001}) == (
        current,
        voltage,
        -power,
        rate,
    )

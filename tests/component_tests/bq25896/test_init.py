"""Tests for the bq25896 configuration: field validation, register packing and the watchdog check."""

import pytest

from esphome.components.bq25896 import CONFIG_SCHEMA, _check_watchdog, build_writes
from esphome.components.const import CONF_CHARGE_CURRENT
import esphome.config_validation as cv
from esphome.const import CONF_UPDATE_INTERVAL, CONF_WATCHDOG
from esphome.core import TimePeriod
from esphome.types import ConfigType

# Every option set, as in tests/components/bq25896/test.esp32-idf.yaml
FULL_CONFIG: ConfigType = {
    "input_current_limit": "3A",
    "ilim_pin_enabled": False,
    "charge_current": "1024mA",
    "precharge_current": "64mA",
    "termination_current": "128mA",
    "charge_voltage": "4.208V",
    "minimum_system_voltage": "3.3V",
    "charge_enabled": True,
    "watchdog": "160s",
}


def _validate(config: ConfigType) -> ConfigType:
    return CONFIG_SCHEMA({"id": "charger", "i2c_id": "i2c_bus", **config})


def test_full_config_packs_registers_in_write_order() -> None:
    # (register, mask, value), the table test_bq25896.cpp writes
    assert build_writes(_validate(FULL_CONFIG)) == [
        (0x07, 0x30, 0x30),
        (0x00, 0x7F, 0x3A),
        (0x04, 0x7F, 0x10),
        (0x05, 0xFF, 0x01),
        (0x06, 0xFC, 0x5C),
        (0x03, 0x1E, 0x16),
    ]


def test_defaults_leave_the_input_limits_alone() -> None:
    writes = build_writes(_validate({}))
    assert [reg for reg, _, _ in writes] == [0x07, 0x04, 0x05, 0x06, 0x03]
    # The reset values: watchdog off, 2048 mA, 128/256 mA, 4.208 V, 3.5 V with charging on
    assert writes == [
        (0x07, 0x30, 0x00),
        (0x04, 0x7F, 0x20),
        (0x05, 0xFF, 0x13),
        (0x06, 0xFC, 0x5C),
        (0x03, 0x1E, 0x1A),
    ]


@pytest.mark.parametrize(
    ("value", "valid"),
    [
        ("0mA", True),
        ("3008mA", True),
        ("3072mA", False),  # above the 3008 mA clamp
        ("1000mA", False),  # not a 64 mA step
    ],
)
def test_charge_current_range_and_step(value: str, valid: bool) -> None:
    if valid:
        _validate({CONF_CHARGE_CURRENT: value})
    else:
        with pytest.raises(cv.Invalid, match="in steps of 0.064"):
            _validate({CONF_CHARGE_CURRENT: value})


@pytest.mark.parametrize(
    ("watchdog", "interval_s", "valid"),
    [
        ("disabled", 600, True),
        ("40s", 30, True),
        ("40s", 40, False),
        ("160s", 120, True),
        ("disabled", 1, False),
    ],
)
def test_update_interval_must_beat_the_watchdog(
    watchdog: str, interval_s: int, valid: bool
) -> None:
    config = {
        CONF_WATCHDOG: watchdog,
        CONF_UPDATE_INTERVAL: TimePeriod(seconds=interval_s),
    }
    if valid:
        _check_watchdog(config)
    else:
        with pytest.raises(cv.Invalid, match="shorter than the 40 s watchdog|at least"):
            _check_watchdog(config)

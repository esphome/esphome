"""Validate the sensors the daly_bms component declares."""

from typing import Any

from esphome.components.daly_bms import sensor as daly_bms
from esphome.const import CONF_NAME
from esphome.core import CORE


def _validate(config: Any) -> Any:
    """Validate a sensor block as the top-level schema would."""
    CORE.data = {}
    CORE._target_platform = "esp32"  # noqa: SLF001
    CORE.loaded_integrations = set()
    return daly_bms.CONFIG_SCHEMA({daly_bms.CONF_BMS_DALY_ID: "hub", **config})


def test_remaining_capacity_is_not_typed_as_voltage() -> None:
    """A remaining-capacity sensor is an Ampere-hour gauge, not a voltage one."""
    conf = _validate(
        {
            daly_bms.CONF_REMAINING_CAPACITY: {CONF_NAME: "Remaining capacity"},
        }
    )
    entry = conf[daly_bms.CONF_REMAINING_CAPACITY]
    assert entry["unit_of_measurement"] == "Ah"
    # no voltage device class on an Ampere-hour sensor
    assert entry.get("device_class") != "voltage"


def test_voltage_sensor_keeps_the_voltage_device_class() -> None:
    """The actual voltage sensors keep their device class."""
    conf = _validate(
        {
            daly_bms.CONF_VOLTAGE: {CONF_NAME: "Pack voltage"},
        }
    )
    entry = conf[daly_bms.CONF_VOLTAGE]
    assert entry["unit_of_measurement"] == "V"
    assert entry["device_class"] == "voltage"

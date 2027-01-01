"""Tests for how tca9548a records its ports for the i2c limit checks."""

from esphome.components import i2c, tca9548a
from esphome.components.tca9548a import CONF_BUS_ID
from esphome.const import CONF_CHANNELS, CONF_I2C_ID, CONF_ID
from esphome.core import ID


def test_each_port_is_recorded_with_its_multiplexer_and_bus() -> None:
    tca9548a._inherit_bus_settings(
        {
            CONF_ID: ID("mux"),
            CONF_I2C_ID: ID("bus"),
            CONF_CHANNELS: [{CONF_BUS_ID: ID("port0")}, {CONF_BUS_ID: ID("port1")}],
        }
    )
    assert i2c._get_data().ports == [
        (ID("port0"), ID("mux"), ID("bus")),
        (ID("port1"), ID("mux"), ID("bus")),
    ]

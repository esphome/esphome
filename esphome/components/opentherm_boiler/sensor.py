import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import CONF_ID, STATE_CLASS_MEASUREMENT, UNIT_PERCENT
from esphome.types import ConfigType

from . import CONF_CH_SETPOINT, CONF_OPENTHERM_BOILER_ID, OpenthermBoilerHub

CONF_MAX_MODULATION_LEVEL = "max_modulation_level"
CONF_DHW_SETPOINT = "dhw_setpoint"
CONF_MAX_CH_SETPOINT = "max_ch_setpoint"

CONFIG_SCHEMA = {
    cv.GenerateID(CONF_ID): cv.declare_id(cg.EntityBase),
    cv.GenerateID(CONF_OPENTHERM_BOILER_ID): cv.use_id(OpenthermBoilerHub),
    cv.Optional(CONF_CH_SETPOINT): sensor.sensor_schema(
        kind=sensor.TEMPERATURE, state_class=STATE_CLASS_MEASUREMENT
    ),
    cv.Optional(CONF_MAX_MODULATION_LEVEL): sensor.sensor_schema(
        unit_of_measurement=UNIT_PERCENT,
        icon="mdi:percent",
        accuracy_decimals=0,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_DHW_SETPOINT): sensor.sensor_schema(
        kind=sensor.TEMPERATURE, state_class=STATE_CLASS_MEASUREMENT
    ),
    cv.Optional(CONF_MAX_CH_SETPOINT): sensor.sensor_schema(
        kind=sensor.TEMPERATURE, state_class=STATE_CLASS_MEASUREMENT
    ),
}


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_OPENTHERM_BOILER_ID])
    sensors = sensor.sub_sensors(config)
    await sensors(CONF_CH_SETPOINT, hub.set_ch_setpoint_sensor)
    await sensors(CONF_MAX_MODULATION_LEVEL, hub.set_max_modulation_level_sensor)
    await sensors(CONF_DHW_SETPOINT, hub.set_dhw_setpoint_sensor)
    await sensors(CONF_MAX_CH_SETPOINT, hub.set_max_ch_setpoint_sensor)

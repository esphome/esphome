import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_CURRENT,
    CONF_FLOW,
    CONF_HEAD,
    CONF_POWER,
    CONF_SPEED,
    CONF_VOLTAGE,
    DEVICE_CLASS_VOLUME_FLOW_RATE,
    STATE_CLASS_MEASUREMENT,
    UNIT_CUBIC_METER_PER_HOUR,
    UNIT_REVOLUTIONS_PER_MINUTE,
)
from esphome.types import ConfigType

from . import CONF_GRUNDFOS_ALPHA_ID, GrundfosAlpha

DEPENDENCIES = ["grundfos_alpha"]

CONF_MEDIUM_TEMPERATURE = "medium_temperature"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_GRUNDFOS_ALPHA_ID): cv.use_id(GrundfosAlpha),
        cv.Optional(CONF_FLOW): sensor.sensor_schema(
            unit_of_measurement=UNIT_CUBIC_METER_PER_HOUR,
            accuracy_decimals=3,
            device_class=DEVICE_CLASS_VOLUME_FLOW_RATE,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_HEAD): sensor.sensor_schema(kind=sensor.LENGTH_M),
        cv.Optional(CONF_MEDIUM_TEMPERATURE): sensor.sensor_schema(
            kind=sensor.TEMPERATURE
        ),
        cv.Optional(CONF_VOLTAGE): sensor.sensor_schema(
            kind=sensor.VOLTAGE, accuracy_decimals=1
        ),
        cv.Optional(CONF_CURRENT): sensor.sensor_schema(
            kind=sensor.CURRENT, accuracy_decimals=3
        ),
        cv.Optional(CONF_POWER): sensor.sensor_schema(
            kind=sensor.POWER, accuracy_decimals=1
        ),
        cv.Optional(CONF_SPEED): sensor.sensor_schema(
            unit_of_measurement=UNIT_REVOLUTIONS_PER_MINUTE,
            accuracy_decimals=0,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_GRUNDFOS_ALPHA_ID])
    await sensor.sub_sensors(config, hub=hub).each(
        CONF_FLOW,
        CONF_HEAD,
        CONF_MEDIUM_TEMPERATURE,
        CONF_VOLTAGE,
        CONF_CURRENT,
        CONF_POWER,
        CONF_SPEED,
    )

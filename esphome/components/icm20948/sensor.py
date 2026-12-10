from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import sensor
from esphome.components.motion import (
    temperature_sensor_schema,
    temperature_sensor_to_code,
)
import esphome.config_validation as cv
from esphome.const import CONF_TEMPERATURE, CONF_TYPE
from esphome.types import ConfigType

from . import (
    CONF_ICM20948_ID,
    MAGNETIC_FIELD,
    MAGNETOMETER_PUBLISHER,
    ICM20948Component,
)

CONF_MAGNETIC_FIELD_X = "magnetic_field_x"
CONF_MAGNETIC_FIELD_Y = "magnetic_field_y"
CONF_MAGNETIC_FIELD_Z = "magnetic_field_z"
_MAGNETIC_FIELDS = (CONF_MAGNETIC_FIELD_X, CONF_MAGNETIC_FIELD_Y, CONF_MAGNETIC_FIELD_Z)


def _magnetic_field_sensor_schema() -> cv.Schema:
    return sensor.sensor_schema(kind=sensor.MAGNETIC_FIELD, accuracy_decimals=1).extend(
        {cv.GenerateID(CONF_ICM20948_ID): cv.use_id(ICM20948Component)}
    )


# `type` defaults to temperature
CONFIG_SCHEMA = cv.typed_schema(
    {
        CONF_TEMPERATURE: temperature_sensor_schema(
            CONF_ICM20948_ID, ICM20948Component, type_key=False
        ),
        **{x: _magnetic_field_sensor_schema() for x in _MAGNETIC_FIELDS},
    },
    default_type=CONF_TEMPERATURE,
)


async def to_code(config: ConfigType) -> None:
    if config[CONF_TYPE] == CONF_TEMPERATURE:
        await temperature_sensor_to_code(config, CONF_ICM20948_ID)
        return
    var = await sensor.new_sensor(config)
    parent = await cg.get_variable(config[CONF_ICM20948_ID])
    axis = config[CONF_TYPE][-1:]
    MAGNETOMETER_PUBLISHER.add(
        parent, parent_ref(var).publish_state(getattr(MAGNETIC_FIELD, axis))
    )

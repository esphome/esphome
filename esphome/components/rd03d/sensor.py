import esphome.codegen as cg
from esphome.components import sensor
from esphome.components.const import CONF_TARGET_COUNT
import esphome.config_validation as cv
from esphome.const import (
    CONF_ANGLE,
    CONF_DISTANCE,
    CONF_RESOLUTION,
    CONF_SPEED,
    CONF_X,
    CONF_Y,
    DEVICE_CLASS_SPEED,
    STATE_CLASS_MEASUREMENT,
)
from esphome.types import ConfigType

from . import CONF_RD03D_ID, RD03DComponent

DEPENDENCIES = ["rd03d"]

MAX_TARGETS = 3

UNIT_MILLIMETER_PER_SECOND = "mm/s"

TARGET_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_X): sensor.sensor_schema(kind=sensor.DISTANCE_MM),
        cv.Optional(CONF_Y): sensor.sensor_schema(kind=sensor.DISTANCE_MM),
        cv.Optional(CONF_SPEED): sensor.sensor_schema(
            unit_of_measurement=UNIT_MILLIMETER_PER_SECOND,
            accuracy_decimals=0,
            device_class=DEVICE_CLASS_SPEED,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_DISTANCE): sensor.sensor_schema(kind=sensor.DISTANCE_MM),
        cv.Optional(CONF_RESOLUTION): sensor.sensor_schema(kind=sensor.DISTANCE_MM),
        cv.Optional(CONF_ANGLE): sensor.sensor_schema(
            kind=sensor.ANGLE, accuracy_decimals=1
        ),
    }
)

TARGET_KEYS = cv.numbered_keys("target_{}", MAX_TARGETS)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_RD03D_ID): cv.use_id(RD03DComponent),
        cv.Optional(CONF_TARGET_COUNT): sensor.sensor_schema(
            accuracy_decimals=0,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
    }
).extend(cv.indexed_keys(TARGET_KEYS, TARGET_SCHEMA))


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_RD03D_ID])

    sensors = sensor.sub_sensors(config, hub=hub)
    await sensors(CONF_TARGET_COUNT)
    await sensors.indexed(
        TARGET_KEYS,
        CONF_X,
        CONF_Y,
        CONF_SPEED,
        CONF_DISTANCE,
        CONF_RESOLUTION,
        CONF_ANGLE,
        prefix="target",
    )

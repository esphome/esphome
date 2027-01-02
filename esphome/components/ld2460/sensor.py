import esphome.codegen as cg
from esphome.components import sensor
from esphome.components.const import CONF_TARGET_COUNT
import esphome.config_validation as cv
from esphome.const import (
    CONF_ANGLE,
    CONF_DISTANCE,
    CONF_X,
    CONF_Y,
    DEVICE_CLASS_DISTANCE,
)
from esphome.types import ConfigType

from . import CONF_LD2460_ID, LD2460Component

DEPENDENCIES = ["ld2460"]

ICON_ACCOUNT_GROUP = "mdi:account-group"
ICON_ALPHA_X_BOX_OUTLINE = "mdi:alpha-x-box-outline"
ICON_ALPHA_Y_BOX_OUTLINE = "mdi:alpha-y-box-outline"
ICON_FORMAT_TEXT_ROTATION_ANGLE_UP = "mdi:format-text-rotation-angle-up"
ICON_MAP_MARKER_DISTANCE = "mdi:map-marker-distance"

MAX_TARGETS = 5

_TARGET_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_X): sensor.sensor_schema(
            kind=sensor.LENGTH_M,
            device_class=DEVICE_CLASS_DISTANCE,
            icon=ICON_ALPHA_X_BOX_OUTLINE,
            accuracy_decimals=1,
        ),
        cv.Optional(CONF_Y): sensor.sensor_schema(
            kind=sensor.LENGTH_M,
            device_class=DEVICE_CLASS_DISTANCE,
            icon=ICON_ALPHA_Y_BOX_OUTLINE,
            accuracy_decimals=1,
        ),
        cv.Optional(CONF_DISTANCE): sensor.sensor_schema(
            kind=sensor.LENGTH_M,
            device_class=DEVICE_CLASS_DISTANCE,
            icon=ICON_MAP_MARKER_DISTANCE,
        ),
        cv.Optional(CONF_ANGLE): sensor.sensor_schema(
            kind=sensor.ANGLE,
            icon=ICON_FORMAT_TEXT_ROTATION_ANGLE_UP,
            accuracy_decimals=1,
        ),
    }
)

TARGET_KEYS = cv.numbered_keys("target_{}", MAX_TARGETS)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_LD2460_ID): cv.use_id(LD2460Component),
        cv.Optional(CONF_TARGET_COUNT): sensor.sensor_schema(
            accuracy_decimals=0,
            icon=ICON_ACCOUNT_GROUP,
        ),
        **cv.indexed_keys(TARGET_KEYS, _TARGET_SCHEMA),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_LD2460_ID])
    sensors = sensor.sub_sensors(config, hub=hub)
    await sensors(CONF_TARGET_COUNT)
    await sensors.indexed(
        TARGET_KEYS,
        CONF_X,
        CONF_Y,
        CONF_DISTANCE,
        CONF_ANGLE,
        prefix="target",
    )

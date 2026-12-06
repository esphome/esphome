import esphome.codegen as cg
from esphome.components import sensor
from esphome.components.const import CONF_TARGET_COUNT
import esphome.config_validation as cv
from esphome.const import (
    CONF_ANGLE,
    CONF_DISTANCE,
    CONF_ID,
    CONF_RESOLUTION,
    CONF_SPEED,
    CONF_X,
    CONF_Y,
    DEVICE_CLASS_SPEED,
)
from esphome.types import ConfigType

from . import CONF_LD2450_ID, LD2450Component

DEPENDENCIES = ["ld2450"]

CONF_MOVING_TARGET_COUNT = "moving_target_count"
CONF_STILL_TARGET_COUNT = "still_target_count"

ICON_ACCOUNT_GROUP = "mdi:account-group"
ICON_ACCOUNT_SWITCH = "mdi:account-switch"
ICON_ALPHA_X_BOX_OUTLINE = "mdi:alpha-x-box-outline"
ICON_ALPHA_Y_BOX_OUTLINE = "mdi:alpha-y-box-outline"
ICON_FORMAT_TEXT_ROTATION_ANGLE_UP = "mdi:format-text-rotation-angle-up"
ICON_HUMAN_GREETING_PROXIMITY = "mdi:human-greeting-proximity"
ICON_MAP_MARKER_ACCOUNT = "mdi:map-marker-account"
ICON_MAP_MARKER_DISTANCE = "mdi:map-marker-distance"
ICON_RELATION_ZERO_OR_ONE_TO_ZERO_OR_ONE = "mdi:relation-zero-or-one-to-zero-or-one"
ICON_SPEEDOMETER_SLOW = "mdi:speedometer-slow"

MAX_TARGETS = 3
MAX_ZONES = 3

UNIT_MILLIMETER_PER_SECOND = "mm/s"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ID): cv.declare_id(cg.EntityBase),
        cv.GenerateID(CONF_LD2450_ID): cv.use_id(LD2450Component),
        cv.Optional(CONF_TARGET_COUNT): sensor.sensor_schema(
            accuracy_decimals=0,
            filters=sensor.TIMEOUT_THROTTLE_FILTERS,
            icon=ICON_ACCOUNT_GROUP,
        ),
        cv.Optional(CONF_STILL_TARGET_COUNT): sensor.sensor_schema(
            accuracy_decimals=0,
            filters=sensor.TIMEOUT_THROTTLE_FILTERS,
            icon=ICON_HUMAN_GREETING_PROXIMITY,
        ),
        cv.Optional(CONF_MOVING_TARGET_COUNT): sensor.sensor_schema(
            accuracy_decimals=0,
            filters=sensor.TIMEOUT_THROTTLE_FILTERS,
            icon=ICON_ACCOUNT_SWITCH,
        ),
    }
)

CONFIG_SCHEMA = CONFIG_SCHEMA.extend(
    cv.indexed_keys(
        "target_{}",
        MAX_TARGETS,
        cv.Schema(
            {
                cv.Optional(CONF_X): sensor.sensor_schema(
                    kind=sensor.DISTANCE_MM,
                    filters=sensor.TIMEOUT_THROTTLE_FILTERS,
                    icon=ICON_ALPHA_X_BOX_OUTLINE,
                ),
                cv.Optional(CONF_Y): sensor.sensor_schema(
                    kind=sensor.DISTANCE_MM,
                    filters=sensor.TIMEOUT_THROTTLE_FILTERS,
                    icon=ICON_ALPHA_Y_BOX_OUTLINE,
                ),
                cv.Optional(CONF_SPEED): sensor.sensor_schema(
                    device_class=DEVICE_CLASS_SPEED,
                    filters=sensor.TIMEOUT_THROTTLE_FILTERS,
                    icon=ICON_SPEEDOMETER_SLOW,
                    unit_of_measurement=UNIT_MILLIMETER_PER_SECOND,
                ),
                cv.Optional(CONF_ANGLE): sensor.sensor_schema(
                    kind=sensor.ANGLE,
                    filters=sensor.TIMEOUT_THROTTLE_FILTERS,
                    icon=ICON_FORMAT_TEXT_ROTATION_ANGLE_UP,
                    accuracy_decimals=1,
                ),
                cv.Optional(CONF_DISTANCE): sensor.sensor_schema(
                    kind=sensor.DISTANCE_MM,
                    filters=sensor.TIMEOUT_THROTTLE_FILTERS,
                    icon=ICON_MAP_MARKER_DISTANCE,
                ),
                cv.Optional(CONF_RESOLUTION): sensor.sensor_schema(
                    kind=sensor.DISTANCE_MM,
                    filters=sensor.TIMEOUT_THROTTLE_FILTERS,
                    icon=ICON_RELATION_ZERO_OR_ONE_TO_ZERO_OR_ONE,
                ),
            }
        ),
    ),
    cv.indexed_keys(
        "zone_{}",
        MAX_ZONES,
        cv.Schema(
            {
                cv.Optional(CONF_TARGET_COUNT): sensor.sensor_schema(
                    accuracy_decimals=0,
                    filters=sensor.TIMEOUT_THROTTLE_FILTERS,
                    icon=ICON_MAP_MARKER_ACCOUNT,
                ),
                cv.Optional(CONF_STILL_TARGET_COUNT): sensor.sensor_schema(
                    accuracy_decimals=0,
                    filters=sensor.TIMEOUT_THROTTLE_FILTERS,
                    icon=ICON_MAP_MARKER_ACCOUNT,
                ),
                cv.Optional(CONF_MOVING_TARGET_COUNT): sensor.sensor_schema(
                    accuracy_decimals=0,
                    filters=sensor.TIMEOUT_THROTTLE_FILTERS,
                    icon=ICON_MAP_MARKER_ACCOUNT,
                ),
            }
        ),
    ),
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_LD2450_ID])

    sensors = sensor.sub_sensors(config, hub=hub)
    await sensors(CONF_TARGET_COUNT)
    await sensors(CONF_STILL_TARGET_COUNT)
    await sensors(CONF_MOVING_TARGET_COUNT)
    await sensors.indexed(
        cv.numbered_keys("target_{}", MAX_TARGETS),
        CONF_X,
        CONF_Y,
        CONF_SPEED,
        CONF_ANGLE,
        CONF_DISTANCE,
        CONF_RESOLUTION,
        prefix="target",
    )
    await sensors.indexed(
        cv.numbered_keys("zone_{}", MAX_ZONES),
        CONF_TARGET_COUNT,
        CONF_STILL_TARGET_COUNT,
        CONF_MOVING_TARGET_COUNT,
        prefix="zone",
    )

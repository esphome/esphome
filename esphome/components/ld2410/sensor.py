import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_LIGHT,
    CONF_MOVING_DISTANCE,
    DEVICE_CLASS_DISTANCE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_FLASH,
    ICON_LIGHTBULB,
    ICON_MOTION_SENSOR,
    ICON_SIGNAL,
    UNIT_CENTIMETER,
)
from esphome.types import ConfigType

from . import CONF_LD2410_ID, LD2410Component

DEPENDENCIES = ["ld2410"]

CONF_DETECTION_DISTANCE = "detection_distance"
CONF_MOVE_ENERGY = "move_energy"
CONF_MOVING_ENERGY = "moving_energy"
CONF_STILL_DISTANCE = "still_distance"
CONF_STILL_ENERGY = "still_energy"


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ID): cv.declare_id(cg.EntityBase),
        cv.GenerateID(CONF_LD2410_ID): cv.use_id(LD2410Component),
        cv.Optional(CONF_MOVING_DISTANCE): sensor.sensor_schema(
            device_class=DEVICE_CLASS_DISTANCE,
            filters=sensor.TIMEOUT_THROTTLE_FILTERS,
            icon=ICON_SIGNAL,
            unit_of_measurement=UNIT_CENTIMETER,
        ),
        cv.Optional(CONF_STILL_DISTANCE): sensor.sensor_schema(
            device_class=DEVICE_CLASS_DISTANCE,
            filters=sensor.TIMEOUT_THROTTLE_FILTERS,
            icon=ICON_SIGNAL,
            unit_of_measurement=UNIT_CENTIMETER,
        ),
        cv.Optional(CONF_MOVING_ENERGY): sensor.sensor_schema(
            kind=sensor.PERCENT,
            filters=sensor.TIMEOUT_THROTTLE_FILTERS,
            icon=ICON_MOTION_SENSOR,
        ),
        cv.Optional(CONF_STILL_ENERGY): sensor.sensor_schema(
            kind=sensor.PERCENT,
            filters=sensor.TIMEOUT_THROTTLE_FILTERS,
            icon=ICON_FLASH,
        ),
        cv.Optional(CONF_LIGHT): sensor.sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            filters=sensor.TIMEOUT_THROTTLE_FILTERS,
            icon=ICON_LIGHTBULB,
        ),
        cv.Optional(CONF_DETECTION_DISTANCE): sensor.sensor_schema(
            device_class=DEVICE_CLASS_DISTANCE,
            filters=sensor.TIMEOUT_THROTTLE_FILTERS,
            icon=ICON_SIGNAL,
            unit_of_measurement=UNIT_CENTIMETER,
        ),
    }
)

CONFIG_SCHEMA = CONFIG_SCHEMA.extend(
    cv.indexed_keys(
        "g{}",
        9,
        cv.Schema(
            {
                cv.Optional(CONF_MOVE_ENERGY): sensor.sensor_schema(
                    kind=sensor.PERCENT,
                    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
                    filters=sensor.TIMEOUT_THROTTLE_FILTERS,
                    icon=ICON_MOTION_SENSOR,
                ),
                cv.Optional(CONF_STILL_ENERGY): sensor.sensor_schema(
                    kind=sensor.PERCENT,
                    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
                    filters=sensor.TIMEOUT_THROTTLE_FILTERS,
                    icon=ICON_FLASH,
                ),
            }
        ),
        start=0,
    )
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_LD2410_ID])
    sensors = sensor.sub_sensors(config, hub=hub)
    await sensors(CONF_MOVING_DISTANCE, hub.set_moving_target_distance_sensor)
    await sensors(CONF_STILL_DISTANCE, hub.set_still_target_distance_sensor)
    await sensors(CONF_MOVING_ENERGY, hub.set_moving_target_energy_sensor)
    await sensors(CONF_STILL_ENERGY, hub.set_still_target_energy_sensor)
    await sensors(CONF_LIGHT, hub.set_light_sensor)
    await sensors(CONF_DETECTION_DISTANCE, hub.set_detection_distance_sensor)
    await sensors.indexed(
        cv.numbered_keys("g{}", 9, start=0),
        CONF_MOVE_ENERGY,
        CONF_STILL_ENERGY,
        prefix="gate",
    )

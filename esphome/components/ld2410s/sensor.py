import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_DISTANCE,
    DEVICE_CLASS_DISTANCE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_PERCENT,
    ICON_SIGNAL_DISTANCE_VARIANT,
    STATE_CLASS_MEASUREMENT,
    UNIT_CENTIMETER,
    UNIT_PERCENT,
)
from esphome.types import ConfigType

from . import CALIBRATION_DEFINE, CONF_LD2410S_ID, LD2410SComponent

DEPENDENCIES = ["ld2410s"]

CONF_CALIBRATION_PROGRESS = "calibration_progress"

CONFIG_SCHEMA = {
    cv.GenerateID(CONF_LD2410S_ID): cv.use_id(LD2410SComponent),
    cv.Optional(CONF_DISTANCE): sensor.sensor_schema(
        unit_of_measurement=UNIT_CENTIMETER,
        icon=ICON_SIGNAL_DISTANCE_VARIANT,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_DISTANCE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    # Also a calibration started from the vendor's tool
    cv.Optional(CONF_CALIBRATION_PROGRESS): sensor.sensor_schema(
        unit_of_measurement=UNIT_PERCENT,
        icon=ICON_PERCENT,
        accuracy_decimals=0,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
}


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_LD2410S_ID])
    sensors = sensor.sub_sensors(config)
    await sensors(CONF_DISTANCE, hub.set_distance_sensor)
    if CONF_CALIBRATION_PROGRESS in config:
        cg.add_define(CALIBRATION_DEFINE)
    await sensors(CONF_CALIBRATION_PROGRESS, hub.set_calibration_progress_sensor)

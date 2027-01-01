import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_DISPLAY,
    DEVICE_CLASS_LIGHT,
    DEVICE_CLASS_PROBLEM,
    DEVICE_CLASS_RUNNING,
    ENTITY_CATEGORY_DIAGNOSTIC,
)
from esphome.types import ConfigType

from .climate import CONF_MIDEA_ID, AirConditioner, validate_unique_entities

CODEOWNERS = ["@dudanov"]

CONF_DEFROST = "defrost"
CONF_FILTER_ALERT = "filter_alert"
CONF_FOLLOW_ME = "follow_me"
CONF_SELF_CLEANING = "self_cleaning"
CONF_WATER_PUMP = "water_pump"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_MIDEA_ID): cv.use_id(AirConditioner),
        # Group 5
        cv.Optional(CONF_DEFROST): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_RUNNING,
            icon="mdi:snowflake-melt",
        ),
        # Group 2
        cv.Optional(CONF_WATER_PUMP): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_RUNNING,
            icon="mdi:water-pump",
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        # 0xC0 status
        cv.Optional(CONF_FILTER_ALERT): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_PROBLEM,
            icon="mdi:air-filter",
        ),
        cv.Optional(CONF_DISPLAY): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_LIGHT,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        cv.Optional(CONF_FOLLOW_ME): binary_sensor.binary_sensor_schema(
            icon="mdi:thermometer-check",
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        # Self clean property
        cv.Optional(CONF_SELF_CLEANING): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_RUNNING,
            icon="mdi:broom",
        ),
    }
)

FINAL_VALIDATE_SCHEMA = validate_unique_entities("binary_sensor")


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_MIDEA_ID])
    await binary_sensor.sub_binary_sensors(config, hub=hub).each(
        CONF_DEFROST,
        CONF_WATER_PUMP,
        CONF_FILTER_ALERT,
        CONF_DISPLAY,
        CONF_FOLLOW_ME,
        CONF_SELF_CLEANING,
    )

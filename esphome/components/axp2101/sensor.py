import esphome.codegen as cg
from esphome.components import sensor
from esphome.components.const import CONF_VBUS_VOLTAGE
import esphome.config_validation as cv
from esphome.const import (
    CONF_BATTERY_LEVEL,
    CONF_BATTERY_VOLTAGE,
    CONF_INTERNAL_TEMPERATURE,
    ENTITY_CATEGORY_DIAGNOSTIC,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import AXP2101_CHILD_SCHEMA, CONF_AXP2101_ID, DOMAIN

DEPENDENCIES = ["axp2101"]

CONFIG_SCHEMA = cv.All(
    AXP2101_CHILD_SCHEMA.extend(
        {
            cv.Optional(CONF_BATTERY_LEVEL): sensor.sensor_schema(kind=sensor.BATTERY),
            cv.Optional(CONF_BATTERY_VOLTAGE): sensor.sensor_schema(
                kind=sensor.VOLTAGE,
                accuracy_decimals=3,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_VBUS_VOLTAGE): sensor.sensor_schema(
                kind=sensor.VOLTAGE,
                accuracy_decimals=3,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_INTERNAL_TEMPERATURE): sensor.sensor_schema(
                kind=sensor.TEMPERATURE, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
        }
    ),
    cv.has_at_least_one_key(
        CONF_BATTERY_LEVEL,
        CONF_BATTERY_VOLTAGE,
        CONF_VBUS_VOLTAGE,
        CONF_INTERNAL_TEMPERATURE,
    ),
)

# The hub keeps one pointer for each measurement
FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain=sensor.DOMAIN,
    platform=DOMAIN,
    keys=(CONF_AXP2101_ID,),
    message="Only one axp2101 sensor platform entry is allowed per hub",
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_AXP2101_ID])
    cg.add_define("USE_AXP2101_SENSOR")
    await sensor.sub_sensors(config, hub=hub).each(
        CONF_BATTERY_LEVEL,
        CONF_BATTERY_VOLTAGE,
        CONF_VBUS_VOLTAGE,
        CONF_INTERNAL_TEMPERATURE,
    )

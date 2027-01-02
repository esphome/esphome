import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_POWER,
    DEVICE_CLASS_CONNECTIVITY,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_PROBLEM,
    ENTITY_CATEGORY_DIAGNOSTIC,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_DAIKIN_MADOKA_ID, DOMAIN
from .climate import DaikinMadoka

CODEOWNERS = ["@Petapton"]
DEPENDENCIES = ["climate"]
AUTO_LOAD = ["sensor", "text_sensor"]

_DIAGNOSTIC = {"entity_category": ENTITY_CATEGORY_DIAGNOSTIC}
BINARY_SENSORS = {
    "controller_connected": binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_CONNECTIVITY, **_DIAGNOSTIC
    ),
    CONF_POWER: binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_POWER),
    **{
        key: binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_PROBLEM)
        for key in (
            "filter_cleaning",
            "filter_replacement",
            "error",
            "warning",
            "alarm",
        )
    },
    **{
        key: binary_sensor.binary_sensor_schema(icon=icon, **_DIAGNOSTIC)
        for key, icon in {
            "forced_thermo_off": "mdi:thermostat-off",
            "backup_operation": "mdi:backup-restore",
            "commissioning": "mdi:wrench",
            "quick_start": "mdi:rocket-launch-outline",
            "test_operation": "mdi:test-tube",
            "duty_rotation": "mdi:rotate-right",
            "clean_element": "mdi:air-filter",
            "self_cleaning_filter": "mdi:air-filter",
            "dustbox": "mdi:delete-outline",
            "centralized_control": "mdi:remote",
            "range_enabled": "mdi:thermometer-lines",
        }.items()
    },
    "defrost_hot_start": binary_sensor.binary_sensor_schema(icon="mdi:snowflake-melt"),
    "setback_active": binary_sensor.binary_sensor_schema(
        icon="mdi:thermometer-chevron-down"
    ),
    "schedule_enabled": binary_sensor.binary_sensor_schema(icon="mdi:calendar-clock"),
    "holiday_enabled": binary_sensor.binary_sensor_schema(icon="mdi:calendar-star"),
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_DAIKIN_MADOKA_ID): cv.use_id(DaikinMadoka),
            **{cv.Optional(key): schema for key, schema in BINARY_SENSORS.items()},
        }
    ),
    cv.has_at_least_one_key(*BINARY_SENSORS),
)


FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain=binary_sensor.DOMAIN,
    platform=DOMAIN,
    keys=(CONF_DAIKIN_MADOKA_ID,),
    message="Use one daikin_madoka binary_sensor entry per climate controller",
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_DAIKIN_MADOKA_ID])
    cg.add_define("USE_DAIKIN_MADOKA_READINGS")
    cg.add(hub.enable_readings())
    await binary_sensor.sub_binary_sensors(config, hub=hub).each(*BINARY_SENSORS)

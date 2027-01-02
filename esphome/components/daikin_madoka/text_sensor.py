import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC, ICON_FAN
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_DAIKIN_MADOKA_ID, DOMAIN
from .climate import DaikinMadoka

CODEOWNERS = ["@Petapton"]
DEPENDENCIES = ["climate"]
AUTO_LOAD = ["sensor", "binary_sensor"]

_DIAGNOSTIC = {"entity_category": ENTITY_CATEGORY_DIAGNOSTIC}
TEXT_SENSORS = {
    "temperature_profile": text_sensor.text_sensor_schema(icon="mdi:thermostat-auto"),
    "last_fault": text_sensor.text_sensor_schema(icon="mdi:history", **_DIAGNOSTIC),
    "active_fault": text_sensor.text_sensor_schema(icon="mdi:alert-circle-outline"),
    "heating_fan": text_sensor.text_sensor_schema(icon=ICON_FAN),
    "cooling_fan": text_sensor.text_sensor_schema(icon=ICON_FAN),
    **{
        key: text_sensor.text_sensor_schema(**_DIAGNOSTIC)
        for key in (
            "heating_fan_mask",
            "cooling_fan_mask",
            "firmware_version",
            "ble_version",
            "api_version",
            "capability_flags",
            "maintenance_flags",
        )
    },
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_DAIKIN_MADOKA_ID): cv.use_id(DaikinMadoka),
            **{cv.Optional(key): schema for key, schema in TEXT_SENSORS.items()},
        }
    ),
    cv.has_at_least_one_key(*TEXT_SENSORS),
)


FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain=text_sensor.DOMAIN,
    platform=DOMAIN,
    keys=(CONF_DAIKIN_MADOKA_ID,),
    message="Use one daikin_madoka text_sensor entry per climate controller",
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_DAIKIN_MADOKA_ID])
    cg.add_define("USE_DAIKIN_MADOKA_READINGS")
    cg.add(hub.enable_readings())
    await text_sensor.sub_text_sensors(config, hub=hub).each(*TEXT_SENSORS)

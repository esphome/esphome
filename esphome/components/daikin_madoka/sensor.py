import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_TEMPERATURE_DELTA,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_BRIGHTNESS_6,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_DAIKIN_MADOKA_ID, DOMAIN
from .climate import DaikinMadoka

CODEOWNERS = ["@Petapton"]
DEPENDENCIES = ["climate"]
AUTO_LOAD = ["binary_sensor", "text_sensor"]

_DIAGNOSTIC = {"entity_category": ENTITY_CATEGORY_DIAGNOSTIC}
_TEMPERATURE = {
    "device_class": DEVICE_CLASS_TEMPERATURE,
    "unit_of_measurement": UNIT_CELSIUS,
    "accuracy_decimals": 1,
}
SENSORS = {
    "room_temperature": sensor.sensor_schema(
        **_TEMPERATURE, state_class=STATE_CLASS_MEASUREMENT
    ),
    "heating_target": sensor.sensor_schema(**_TEMPERATURE),
    "cooling_target": sensor.sensor_schema(**_TEMPERATURE),
    **{
        f"{mode}_{limit}": sensor.sensor_schema(**_TEMPERATURE, **_DIAGNOSTIC)
        for mode in ("heating", "cooling")
        for limit in ("minimum", "maximum")
    },
    "minimum_gap": sensor.sensor_schema(
        device_class=DEVICE_CLASS_TEMPERATURE_DELTA,
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=0,
        **_DIAGNOSTIC,
    ),
    **{
        key: sensor.sensor_schema(icon=icon, accuracy_decimals=0, **_DIAGNOSTIC)
        for key, icon in {
            "setpoint_mode": "mdi:tune",
            "display_contrast": "mdi:contrast",
            "display_brightness": ICON_BRIGHTNESS_6,
            "ring_brightness": "mdi:circle-outline",
        }.items()
    },
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_DAIKIN_MADOKA_ID): cv.use_id(DaikinMadoka),
            **{cv.Optional(key): schema for key, schema in SENSORS.items()},
        }
    ),
    cv.has_at_least_one_key(*SENSORS),
)


FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain=sensor.DOMAIN,
    platform=DOMAIN,
    keys=(CONF_DAIKIN_MADOKA_ID,),
    message="Use one daikin_madoka sensor entry per climate controller",
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_DAIKIN_MADOKA_ID])
    cg.add_define("USE_DAIKIN_MADOKA_READINGS")
    cg.add(hub.enable_readings())
    await sensor.sub_sensors(config, hub=hub).each(*SENSORS)

import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import CONF_TARGET_TEMPERATURE
from esphome.types import ConfigType

from .water_heater import CONF_HAIER_WATER_HEATER_ID, HonWaterHeater

CONF_AVAILABLE_WATER = "available_water"
CONF_ESTIMATED_HEATING_TIME = "estimated_heating_time"
CONF_PRIMARY_TEMPERATURE = "primary_temperature"
CONF_SECONDARY_TEMPERATURE = "secondary_temperature"

_TEMPERATURE_SENSOR = sensor.sensor_schema(kind=sensor.TEMPERATURE, accuracy_decimals=0)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_HAIER_WATER_HEATER_ID): cv.use_id(HonWaterHeater),
        cv.Optional(CONF_PRIMARY_TEMPERATURE): _TEMPERATURE_SENSOR,
        cv.Optional(CONF_SECONDARY_TEMPERATURE): _TEMPERATURE_SENSOR,
        cv.Optional(CONF_TARGET_TEMPERATURE): _TEMPERATURE_SENSOR,
        cv.Optional(CONF_ESTIMATED_HEATING_TIME): sensor.sensor_schema(
            kind=sensor.DURATION_MIN
        ),
        cv.Optional(CONF_AVAILABLE_WATER): sensor.sensor_schema(kind=sensor.PERCENT),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_HAIER_WATER_HEATER_ID])
    await sensor.sub_sensors(config, hub=hub).each(
        CONF_PRIMARY_TEMPERATURE,
        CONF_SECONDARY_TEMPERATURE,
        CONF_TARGET_TEMPERATURE,
        CONF_ESTIMATED_HEATING_TIME,
        CONF_AVAILABLE_WATER,
    )

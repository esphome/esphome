import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import CONF_BQ76972_ID, BQ76972Component

DEPENDENCIES = ["bq76972"]

CONF_STACK_VOLTAGE = "stack_voltage"

# Ordered as the chip reports them, starting at command 0x68
TEMPERATURE_KEYS = [
    "internal_temperature",
    "cfetoff_temperature",
    "dfetoff_temperature",
    "alert_temperature",
    "ts1_temperature",
    "ts2_temperature",
    "ts3_temperature",
    "hdq_temperature",
    "dchg_temperature",
    "ddsg_temperature",
]

CELL_VOLTAGE_KEYS = cv.numbered_keys("cell_{}_voltage", 16)

voltage_sensor_schema = sensor.sensor_schema(kind=sensor.VOLTAGE, accuracy_decimals=3)

temp_sensor_schema = sensor.sensor_schema(kind=sensor.TEMPERATURE)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_BQ76972_ID): cv.use_id(BQ76972Component),
        cv.Optional(CONF_STACK_VOLTAGE): voltage_sensor_schema,
        **cv.indexed_keys("cell_{}_voltage", 16, voltage_sensor_schema),
        **{cv.Optional(key): temp_sensor_schema for key in TEMPERATURE_KEYS},
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_BQ76972_ID])

    sensors = sensor.sub_sensors(config, hub=hub)
    await sensors(CONF_STACK_VOLTAGE)
    await sensors.indexed(TEMPERATURE_KEYS, prefix="temperature")
    await sensors.indexed(CELL_VOLTAGE_KEYS, prefix="cell_voltage")

import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import CONF_BATTERY_VOLTAGE, CONF_TEMPERATURE
from esphome.types import ConfigType

from . import CONF_RENOGY_INVERTER_BLE_ID, RENOGY_INVERTER_BLE_COMPONENT_SCHEMA

CODEOWNERS = ["@emilioaray-dev"]
DEPENDENCIES = ["renogy_inverter_ble"]

CONF_AC_INPUT_VOLTAGE = "ac_input_voltage"
CONF_AC_OUTPUT_VOLTAGE = "ac_output_voltage"
CONF_AC_OUTPUT_CURRENT = "ac_output_current"
CONF_AC_OUTPUT_FREQUENCY = "ac_output_frequency"
CONF_INPUT_FREQUENCY = "input_frequency"
CONF_LOAD_CURRENT = "load_current"
CONF_LOAD_ACTIVE_POWER = "load_active_power"
CONF_LOAD_APPARENT_POWER = "load_apparent_power"

VOLTAGE_SCHEMA = sensor.sensor_schema(kind=sensor.VOLTAGE, accuracy_decimals=1)
CURRENT_SCHEMA = sensor.sensor_schema(kind=sensor.CURRENT, accuracy_decimals=2)
FREQUENCY_SCHEMA = sensor.sensor_schema(kind=sensor.FREQUENCY, accuracy_decimals=2)

CONFIG_SCHEMA = RENOGY_INVERTER_BLE_COMPONENT_SCHEMA.extend(
    {
        cv.Optional(CONF_AC_INPUT_VOLTAGE): VOLTAGE_SCHEMA,
        cv.Optional(CONF_AC_OUTPUT_VOLTAGE): VOLTAGE_SCHEMA,
        cv.Optional(CONF_AC_OUTPUT_CURRENT): CURRENT_SCHEMA,
        cv.Optional(CONF_AC_OUTPUT_FREQUENCY): FREQUENCY_SCHEMA,
        cv.Optional(CONF_INPUT_FREQUENCY): FREQUENCY_SCHEMA,
        cv.Optional(CONF_BATTERY_VOLTAGE): VOLTAGE_SCHEMA,
        cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(kind=sensor.TEMPERATURE),
        cv.Optional(CONF_LOAD_CURRENT): CURRENT_SCHEMA,
        cv.Optional(CONF_LOAD_ACTIVE_POWER): sensor.sensor_schema(
            kind=sensor.POWER, accuracy_decimals=0
        ),
        cv.Optional(CONF_LOAD_APPARENT_POWER): sensor.sensor_schema(
            kind=sensor.APPARENT_POWER, accuracy_decimals=0
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_RENOGY_INVERTER_BLE_ID])
    await sensor.sub_sensors(config, hub=hub).each(
        CONF_AC_INPUT_VOLTAGE,
        CONF_AC_OUTPUT_VOLTAGE,
        CONF_AC_OUTPUT_CURRENT,
        CONF_AC_OUTPUT_FREQUENCY,
        CONF_INPUT_FREQUENCY,
        CONF_BATTERY_VOLTAGE,
        CONF_TEMPERATURE,
        CONF_LOAD_CURRENT,
        CONF_LOAD_ACTIVE_POWER,
        CONF_LOAD_APPARENT_POWER,
    )

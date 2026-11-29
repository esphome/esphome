import esphome.codegen as cg
from esphome.components import sensor
from esphome.components.const import CONF_CHARGE_CURRENT
import esphome.config_validation as cv
from esphome.const import CONF_BATTERY_VOLTAGE, CONF_BUS_VOLTAGE
from esphome.types import ConfigType

from .. import CONF_BQ25896_ID, BQ25896BaseSchema

DEPENDENCIES = ["bq25896"]

CONF_SYSTEM_VOLTAGE = "system_voltage"

_VOLTAGE_SCHEMA = sensor.sensor_schema(kind=sensor.VOLTAGE, accuracy_decimals=2)
_KEYS = (
    CONF_BATTERY_VOLTAGE,
    CONF_SYSTEM_VOLTAGE,
    CONF_BUS_VOLTAGE,
    CONF_CHARGE_CURRENT,
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_BATTERY_VOLTAGE): _VOLTAGE_SCHEMA,
            cv.Optional(CONF_SYSTEM_VOLTAGE): _VOLTAGE_SCHEMA,
            cv.Optional(CONF_BUS_VOLTAGE): _VOLTAGE_SCHEMA,
            cv.Optional(CONF_CHARGE_CURRENT): sensor.sensor_schema(
                kind=sensor.CURRENT, accuracy_decimals=2
            ),
        }
    ).extend(BQ25896BaseSchema),
    cv.has_at_least_one_key(*_KEYS),
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_BQ25896_ID])
    cg.add_define("USE_BQ25896_SENSOR")
    sensors = sensor.sub_sensors(config)
    await sensors(CONF_BATTERY_VOLTAGE, hub.set_battery_voltage_sensor)
    await sensors(CONF_SYSTEM_VOLTAGE, hub.set_system_voltage_sensor)
    await sensors(CONF_BUS_VOLTAGE, hub.set_bus_voltage_sensor)
    await sensors(CONF_CHARGE_CURRENT, hub.set_charge_current_sensor)

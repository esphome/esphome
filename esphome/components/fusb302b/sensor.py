import esphome.codegen as cg
from esphome.components import sensor
from esphome.components.const import CONF_VBUS_VOLTAGE
import esphome.config_validation as cv
from esphome.const import (
    CONF_CURRENT,
    CONF_UPDATE_INTERVAL,
    CONF_VOLTAGE,
    ENTITY_CATEGORY_DIAGNOSTIC,
)
from esphome.types import ConfigType

from . import CONF_FUSB302B_ID, FUSB302B

DEPENDENCIES = ["fusb302b"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_FUSB302B_ID): cv.use_id(FUSB302B),
        cv.Optional(CONF_VOLTAGE): sensor.sensor_schema(
            kind=sensor.VOLTAGE,
            accuracy_decimals=1,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        cv.Optional(CONF_CURRENT): sensor.sensor_schema(
            kind=sensor.CURRENT,
            accuracy_decimals=2,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        cv.Optional(CONF_VBUS_VOLTAGE): sensor.sensor_schema(
            kind=sensor.VOLTAGE,
            accuracy_decimals=1,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ).extend(
            {
                cv.Optional(CONF_UPDATE_INTERVAL, default="60s"): cv.All(
                    cv.update_interval, cv.Range(min=cv.TimePeriod(seconds=1))
                )
            }
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_FUSB302B_ID])
    sensors = sensor.sub_sensors(config, hub=hub)
    await sensors.each(CONF_VOLTAGE, CONF_CURRENT)
    if (vbus_voltage := config.get(CONF_VBUS_VOLTAGE)) is not None:
        cg.add_define("USE_FUSB302B_VBUS_VOLTAGE")
        await sensors(CONF_VBUS_VOLTAGE)
        cg.add(
            hub.set_vbus_voltage_update_interval(
                vbus_voltage[CONF_UPDATE_INTERVAL].total_milliseconds
            )
        )

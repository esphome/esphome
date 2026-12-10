import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.types import ConfigType

from .. import (
    CONF_DPT,
    CONF_GROUP_ADDRESS,
    CONF_KNX_ID,
    CONF_READ_ON_BOOT,
    LISTENER_SCHEMA,
    dpt,
    dpt_expression,
    group_address,
    knx_ns,
    register_listener,
)

DEPENDENCIES = ["knx"]

KnxSensor = knx_ns.class_("KnxSensor", sensor.Sensor)

CONFIG_SCHEMA = (
    sensor.sensor_schema(KnxSensor)
    .extend(LISTENER_SCHEMA)
    .extend(
        {
            cv.Required(CONF_GROUP_ADDRESS): group_address,
            cv.Required(CONF_DPT): dpt,
        }
    )
)


async def to_code(config: ConfigType) -> None:
    var = await sensor.new_sensor(config, dpt_expression(config[CONF_DPT]))
    hub = await cg.get_variable(config[CONF_KNX_ID])
    cg.add(
        register_listener(
            hub, config[CONF_GROUP_ADDRESS], var, config[CONF_READ_ON_BOOT]
        )
    )

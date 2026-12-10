import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.types import ConfigType

from .. import (
    CONF_GROUP_ADDRESS,
    CONF_KNX_ID,
    CONF_READ_ON_BOOT,
    LISTENER_SCHEMA,
    group_address,
    knx_ns,
    register_listener,
)

DEPENDENCIES = ["knx"]

KnxBinarySensor = knx_ns.class_("KnxBinarySensor", binary_sensor.BinarySensor)

CONFIG_SCHEMA = (
    binary_sensor.binary_sensor_schema(KnxBinarySensor)
    .extend(LISTENER_SCHEMA)
    .extend({cv.Required(CONF_GROUP_ADDRESS): group_address})
)


async def to_code(config: ConfigType) -> None:
    var = await binary_sensor.new_binary_sensor(config)
    hub = await cg.get_variable(config[CONF_KNX_ID])
    cg.add(
        register_listener(
            hub, config[CONF_GROUP_ADDRESS], var, config[CONF_READ_ON_BOOT]
        )
    )

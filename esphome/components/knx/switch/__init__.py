import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_ADDRESS
from esphome.types import ConfigType

from .. import (
    CONF_KNX_ID,
    CONF_READ_ON_BOOT,
    CONF_STATE_ADDRESS,
    LISTENER_SCHEMA,
    group_address,
    knx_ns,
    register_listener,
)

DEPENDENCIES = ["knx"]

KnxSwitch = knx_ns.class_("KnxSwitch", switch.Switch)

CONFIG_SCHEMA = (
    switch.switch_schema(KnxSwitch)
    .extend(LISTENER_SCHEMA)
    .extend(
        {
            cv.Required(CONF_ADDRESS): group_address,
            cv.Optional(CONF_STATE_ADDRESS): group_address,
        }
    )
)


async def to_code(config: ConfigType) -> None:
    address = config[CONF_ADDRESS]
    state_address = config.get(CONF_STATE_ADDRESS, address)
    var = await switch.new_switch(config, address, state_address == address)
    hub = await cg.get_variable(config[CONF_KNX_ID])
    await cg.register_parented(var, hub)
    cg.add(register_listener(hub, state_address, var, config[CONF_READ_ON_BOOT]))

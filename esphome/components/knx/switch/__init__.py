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
    group_addresses,
    knx_ns,
    register_listeners,
)

DEPENDENCIES = ["knx"]

KnxSwitch = knx_ns.class_("KnxSwitch", switch.Switch)

CONFIG_SCHEMA = (
    switch.switch_schema(KnxSwitch)
    .extend(LISTENER_SCHEMA)
    .extend(
        {
            cv.Required(CONF_ADDRESS): group_address,
            cv.Optional(CONF_STATE_ADDRESS): group_addresses,
        }
    )
)


async def to_code(config: ConfigType) -> None:
    address = config[CONF_ADDRESS]
    state_addresses = config.get(CONF_STATE_ADDRESS, [address])
    # With no address for feedback, the state is published when the command is sent
    var = await switch.new_switch(config, address, state_addresses == [address])
    hub = await cg.get_variable(config[CONF_KNX_ID])
    await cg.register_parented(var, hub)
    register_listeners(hub, state_addresses, var, config[CONF_READ_ON_BOOT])

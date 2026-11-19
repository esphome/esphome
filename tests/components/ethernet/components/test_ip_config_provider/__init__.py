"""Test consumer of the Ethernet boot-time IP configuration API."""

import esphome.codegen as cg
from esphome.components import ethernet
from esphome.components.network import require_ipv4
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["ethernet"]
DOMAIN = "test_ip_config_provider"

CONF_ETHERNET_ID = "ethernet_id"
CONF_USE_STATIC_IP = "use_static_ip"

ns = cg.esphome_ns.namespace(DOMAIN)
TestIPConfigProvider = ns.class_(
    "TestIPConfigProvider", cg.Component, ethernet.EthernetIPConfigProvider
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(TestIPConfigProvider),
            cv.Optional(CONF_ETHERNET_ID): cv.use_id(ethernet.EthernetComponent),
            cv.Optional(CONF_USE_STATIC_IP, default=True): cv.boolean,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    require_ipv4(DOMAIN),
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID], config[CONF_USE_STATIC_IP])
    await cg.register_component(var, config)
    await ethernet.register_ip_config_provider(var, config.get(CONF_ETHERNET_ID))

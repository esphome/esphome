"""Test caller of EthernetComponent::set_manual_ip()."""

import esphome.codegen as cg
from esphome.components import ethernet
from esphome.components.network import require_ipv4
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["ethernet"]
DOMAIN = "test_manual_ip_setter"

CONF_USE_STATIC_IP = "use_static_ip"

ns = cg.esphome_ns.namespace(DOMAIN)
TestManualIPSetter = ns.class_("TestManualIPSetter", cg.Component)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(TestManualIPSetter),
            cv.Optional(CONF_USE_STATIC_IP, default=True): cv.boolean,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    require_ipv4(DOMAIN),
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID], config[CONF_USE_STATIC_IP])
    await cg.register_component(var, config)
    ethernet.request_manual_ip_setter()

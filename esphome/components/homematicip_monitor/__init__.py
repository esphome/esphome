"""Shows what a Homematic IP device and the controller that it belongs to say to each other. Never sends."""

from esphome import automation
import esphome.codegen as cg
from esphome.components.homematicip import (
    final_validate_packet_interface,
    validate_code,
)
from esphome.components.packet_interface import CONF_PACKET_INTERFACE, PacketInterface
import esphome.config_validation as cv
from esphome.const import CONF_CODE
from esphome.types import ConfigType

AUTO_LOAD = ["homematicip"]
CODEOWNERS = ["@RaHehl"]
DEPENDENCIES = ["packet_interface"]
DOMAIN = "homematicip_monitor"

homematicip_monitor_ns = cg.esphome_ns.namespace("homematicip_monitor")
HomematicIPMonitor = homematicip_monitor_ns.class_("HomematicIPMonitor", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(HomematicIPMonitor),
        cv.GenerateID(CONF_PACKET_INTERFACE): cv.use_id(PacketInterface),
    }
).extend(cv.COMPONENT_SCHEMA)
FINAL_VALIDATE_SCHEMA = final_validate_packet_interface


async def to_code(config: ConfigType) -> None:
    interface = await cg.get_variable(config[CONF_PACKET_INTERFACE])
    await cg.new_component(config, interface)
    # For the firmware and mode in a request to be paired
    cg.add_define("USE_HOMEMATICIP_CUSTOM")


automation.register_apply_action(
    "homematicip_monitor.start",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(HomematicIPMonitor),
            cv.Required(CONF_CODE): cv.templatable(cv.sensitive(validate_code)),
        }
    ),
    automation.ApplyCall("start({})", ((CONF_CODE, cg.std_string),)),
)

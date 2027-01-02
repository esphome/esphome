"""Shows what a Homematic IP device and the controller that it belongs to say to each other. Never sends."""

import re

from esphome import automation
import esphome.codegen as cg
from esphome.components.homematicip import (
    final_validate_packet_interface,
    validate_code,
)
from esphome.components.packet_interface import CONF_PACKET_INTERFACE, PacketInterface
import esphome.config_validation as cv
from esphome.const import CONF_CODE, CONF_KEY
from esphome.types import ConfigType

AUTO_LOAD = ["homematicip"]
CODEOWNERS = ["@RaHehl"]
DEPENDENCIES = ["packet_interface"]
DOMAIN = "homematicip_monitor"

CONF_SHOW_KEY = "show_key"
# As resume() in homematicip_monitor.cpp reads it
_KEY_PATTERN = re.compile(r"[0-9A-Fa-f]{38}")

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


def validate_key(value: object) -> str:
    value = cv.string_strict(value)
    if not _KEY_PATTERN.fullmatch(value):
        raise cv.Invalid(
            "Not a key that the log of the monitor shows, which has 38 hexadecimal digits"
        )
    return value


ACTION_SCHEMA = cv.Schema({cv.GenerateID(): cv.use_id(HomematicIPMonitor)})

automation.register_apply_action(
    "homematicip_monitor.start",
    ACTION_SCHEMA.extend(
        {
            cv.Required(CONF_CODE): cv.templatable(cv.sensitive(validate_code)),
            cv.Optional(CONF_SHOW_KEY, default=False): cv.templatable(cv.boolean),
        }
    ),
    automation.ApplyCall(
        "start({}, {})", ((CONF_CODE, cg.std_string), (CONF_SHOW_KEY, cg.bool_))
    ),
)
automation.register_apply_action(
    "homematicip_monitor.resume",
    ACTION_SCHEMA.extend(
        {cv.Required(CONF_KEY): cv.templatable(cv.sensitive(validate_key))}
    ),
    automation.ApplyCall("resume({})", ((CONF_KEY, cg.std_string),)),
)
automation.register_apply_action(
    "homematicip_monitor.stop",
    automation.maybe_simple_id(ACTION_SCHEMA),
    automation.ApplyCall("stop()"),
)

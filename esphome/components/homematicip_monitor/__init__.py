"""Shows what a Homematic IP device and the controller that it belongs to say to each other. Never sends."""

from esphome import automation
import esphome.codegen as cg
from esphome.components.homematicip import (
    CONF_NETWORK_KEY,
    final_validate_packet_interface,
    validate_code,
)
from esphome.components.packet_interface import CONF_PACKET_INTERFACE, PacketInterface
import esphome.config_validation as cv
from esphome.const import CONF_CODE, CONF_DEVICE
from esphome.types import ConfigType

AUTO_LOAD = ["homematicip"]
CODEOWNERS = ["@RaHehl"]
DEPENDENCIES = ["logger", "packet_interface"]  # It only writes to the log
DOMAIN = "homematicip_monitor"

CONF_SHOW_KEY = "show_key"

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
        {cv.Required(CONF_NETWORK_KEY): cv.templatable(cv.bind_key(name="Network key"))}
    ),
    automation.ApplyCall("resume({})", ((CONF_NETWORK_KEY, cg.std_string),)),
)
automation.register_apply_action(
    "homematicip_monitor.list",
    automation.maybe_simple_id(ACTION_SCHEMA),
    automation.ApplyCall("list()"),
)
automation.register_apply_action(
    "homematicip_monitor.select",
    ACTION_SCHEMA.extend(
        {cv.Required(CONF_DEVICE): cv.templatable(cv.positive_not_null_int)}
    ),
    automation.ApplyCall("select({})", ((CONF_DEVICE, cg.int32),)),
)
automation.register_apply_action(
    "homematicip_monitor.stop",
    automation.maybe_simple_id(ACTION_SCHEMA),
    automation.ApplyCall("stop()"),
)

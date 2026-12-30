import esphome.codegen as cg
from esphome.components import serial_proxy
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

CODEOWNERS = ["@kbx81", "@puddly"]
DEPENDENCIES = ["serial_proxy"]
DOMAIN = "ezsp_proxy_tap"

CONF_SERIAL_PROXY_ID = "serial_proxy_id"

ezsp_proxy_tap_ns = cg.esphome_ns.namespace("ezsp_proxy_tap")
EzspProxyTap = ezsp_proxy_tap_ns.class_(
    "EzspProxyTap", cg.Component, serial_proxy.SerialProxyTap
)


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(EzspProxyTap),
        cv.Required(CONF_SERIAL_PROXY_ID): cv.use_id(serial_proxy.SerialProxy),
    }
).extend(cv.COMPONENT_SCHEMA)


def _final_validate(config: ConfigType) -> None:
    serial_proxy.claim_tap(config[CONF_SERIAL_PROXY_ID], f"{DOMAIN} {config[CONF_ID]}")


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    sp = await cg.get_variable(config[CONF_SERIAL_PROXY_ID])
    await cg.new_component(config, sp)

    cg.add_define("USE_EZSP_PROXY_TAP")

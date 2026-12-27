"""Test-only writable domain for esphome#23830: stalls `stall_ms` on every `stall_every`-th od_write chunk."""

import esphome.codegen as cg
from esphome.components import canopen
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_INDEX
from esphome.types import ConfigType

DEPENDENCIES = ["canopen"]
DOMAIN = "slow_domain"
ns = cg.esphome_ns.namespace("slow_domain")
SlowDomain = ns.class_("SlowDomain", cg.Component)

CONFIG_SCHEMA = cv.ensure_list(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SlowDomain),
            cv.GenerateID(canopen.CONF_CANOPEN_ID): cv.use_id(canopen.CANopenComponent),
            cv.Optional(CONF_INDEX, default=0x2000): cv.hex_uint16_t,
            cv.Optional("stall_every", default=20): cv.int_range(0, 1000),
            cv.Optional("stall_ms", default=800): cv.int_range(0, 5000),
        }
    ).extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    for conf in config:
        var = cg.new_Pvariable(
            conf[CONF_ID], conf[CONF_INDEX], conf["stall_every"], conf["stall_ms"]
        )
        await cg.register_component(var, conf)
        canopen.enable_sdo_block(16)
        canopen.request_od(conf[canopen.CONF_CANOPEN_ID], vars=1, handlers=1)
        cg.add(var.set_canopen(await cg.get_variable(conf[canopen.CONF_CANOPEN_ID])))

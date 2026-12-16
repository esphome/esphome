"""Test-only: OD entries with OdObject handlers on a canopen node (esphome#23440 bench test)."""

import esphome.codegen as cg
from esphome.components import canopen
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["canopen"]
DOMAIN = "odtest"
MULTI_CONF = True

ns = cg.esphome_ns.namespace("odtest")
OdTest = ns.class_("OdTest", cg.Component)
BAD_MODES = {"none": 0, "missing": 1, "dup": 2}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(OdTest),
        cv.GenerateID(canopen.CONF_CANOPEN_ID): cv.use_id(canopen.CANopenComponent),
        cv.Optional("full", default=True): cv.boolean,
        cv.Optional("value_2100", default=0x20202000): cv.hex_uint32_t,
        # test-only misuse: a handler for a missing entry, or a second handler (both fail the hub's setup)
        cv.Optional("bad", default="none"): cv.one_of(*BAD_MODES),
        # test-only: this many add_var() calls more than declared with request_od()
        cv.Optional("overflow", default=0): cv.int_range(0, 8),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[canopen.CONF_CANOPEN_ID])
    var = cg.new_Pvariable(
        config[CONF_ID],
        hub,
        config["full"],
        config["value_2100"],
        BAD_MODES[config["bad"]] + 16 * config["overflow"],
    )
    if config["full"]:
        # 0x2100-0x2106, 0x2108, 0x2109 vars; 0x2107 record (3 subs); 10 handlers + 1 for the bad cases
        canopen.request_od(
            config[canopen.CONF_CANOPEN_ID],
            vars=9,
            records=1,
            record_subs=3,
            handlers=11,
        )
    else:
        canopen.request_od(config[canopen.CONF_CANOPEN_ID], vars=1, handlers=1)
    await cg.register_component(var, config)

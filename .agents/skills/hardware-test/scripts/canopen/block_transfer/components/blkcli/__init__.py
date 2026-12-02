"""Test-only raw-frame SDO client (block and segmented; expedited only for the upload size write) for the esphome#23502 bench test.

It talks CiA 301 frames through canbus send_data / add_frame_callback, as python-canopen would, and runs one
test plan (`plan`) once per boot after `start_delay`.
"""

import esphome.codegen as cg
from esphome.components import canbus
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["canbus"]
DOMAIN = "blkcli"

ns = cg.esphome_ns.namespace("blkcli")
BlkCli = ns.class_("BlkCli", cg.Component)
# in the order of the C++ PLANS table
PLANS = ["main", "pico", "base", "loop", "quick", "picoul", "picodl", "main32", "pico2"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(BlkCli),
        cv.Required("canbus_id"): cv.use_id(canbus.CanbusComponent),
        cv.Optional("server", default=0x20): cv.int_range(1, 127),
        cv.Optional("plan", default="main"): cv.one_of(*PLANS, lower=True),
        cv.Optional("start_delay", default="4s"): cv.positive_time_period_milliseconds,
        cv.Optional("repeat", default=1): cv.int_range(1, 1000),
        cv.Optional("stim", default=False): cv.boolean,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    bus = await cg.get_variable(config["canbus_id"])
    var = cg.new_Pvariable(
        config[CONF_ID],
        bus,
        config["server"],
        PLANS.index(config["plan"]),
        config["start_delay"].total_milliseconds,
        config["repeat"],
        config["stim"],
    )
    await cg.register_component(var, config)

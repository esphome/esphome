"""Test-only SDO download client for esphome#23830 that behaves like python-canopen 2.4.1.

Block download (BlockDownloadStream): sends a whole sub-block, then reads ONE queued response with a 2 s timeout and
takes it as the acknowledgement of that sub-block; ackseq < sent segments -> resend from segment ackseq+1 as a new
sub-block numbered from 1. Before the initiate and the end request the response queue is cleared (request_response).
Segmented download as SdoClient.download: one request/response per segment.
"""

import esphome.codegen as cg
from esphome.components import canbus
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["canbus"]
DOMAIN = "pycli"
ns = cg.esphome_ns.namespace("pycli")
PyCli = ns.class_("PyCli", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(PyCli),
        cv.Required("canbus_id"): cv.use_id(canbus.CanbusComponent),
        cv.Optional("server", default=0x10): cv.int_range(1, 127),
        cv.Optional("plan", default=0): cv.int_range(0, 2),
        cv.Optional("start_delay", default="4s"): cv.positive_time_period_milliseconds,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    bus = await cg.get_variable(config["canbus_id"])
    var = cg.new_Pvariable(
        config[CONF_ID],
        bus,
        config["server"],
        config["plan"],
        config["start_delay"].total_milliseconds,
    )
    await cg.register_component(var, config)

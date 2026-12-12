"""Test-only: SDO server objects for the block transfer bench test (esphome#23502).

0x3000 download sink domain (checks pattern and CRC), 0x3001 u32 upload size, 0x3100 upload source domain.
"""

import esphome.codegen as cg
from esphome.components import canopen
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["canopen"]
DOMAIN = "blksrv"

ns = cg.esphome_ns.namespace("blksrv")
BlkSrv = ns.class_("BlkSrv", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(BlkSrv),
        cv.GenerateID(canopen.CONF_CANOPEN_ID): cv.use_id(canopen.CANopenComponent),
        # count the stimulus frames (0x1B0 counter) and 0x730 heartbeats on another local node
        cv.Optional("listen_canopen_id"): cv.use_id(canopen.CANopenComponent),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[canopen.CONF_CANOPEN_ID])
    var = cg.new_Pvariable(config[CONF_ID], hub)
    canopen.request_od(config[canopen.CONF_CANOPEN_ID], vars=3, handlers=2)
    await cg.register_component(var, config)
    if (lid := config.get("listen_canopen_id")) is not None:
        cg.add(var.set_listen(await cg.get_variable(lid)))

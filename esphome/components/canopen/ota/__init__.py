"""`ota: - platform: canopen`: firmware download over CAN on the program download objects of CiA 302-3.

0x1F50 program data, 0x1F51 program control, 0x1F56 program identification (CRC32), 0x1F57 flash status. Only built
with this platform: nothing here is compiled for a node without it.
"""

import esphome.codegen as cg
from esphome.components import canopen
from esphome.components.ota import BASE_OTA_SCHEMA, OTAComponent, ota_to_code
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

CODEOWNERS = ["@mrk-its"]
DEPENDENCIES = ["canopen"]

CONF_REBOOT = "reboot"
# segments per SDO block when the hub's sdo_block_size isn't set: must fit the canbus platform's RX queue
DEFAULT_SDO_BLOCK_SIZE = 16
# the entries ProgramDownload::set_canopen() adds: 0x1F50 / 0x1F51 / 0x1F56 / 0x1F57, each subs 0 and 1, handlers
# on 0x1F50 and 0x1F51
_OD_RECORDS = 4
_OD_RECORD_SUBS = 2 * _OD_RECORDS
_OD_HANDLERS = 2

CANopenOTAComponent = canopen.ns.class_("CANopenOTAComponent", OTAComponent)


CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CANopenOTAComponent),
            cv.GenerateID(canopen.CONF_CANOPEN_ID): cv.use_id(canopen.CANopenComponent),
            # reboot into the new image when the program is started
            cv.Optional(CONF_REBOOT, default=True): cv.boolean,
        }
    )
    .extend(BASE_OTA_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)


def _final_validate(config: ConfigType) -> ConfigType:
    # the program download objects are in the node's OD
    canopen.require_node_id(config[canopen.CONF_CANOPEN_ID], "ota canopen")
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await ota_to_code(var, config)
    await cg.register_component(var, config)

    hub = await cg.get_variable(config[canopen.CONF_CANOPEN_ID])
    canopen.enable_sdo_block(DEFAULT_SDO_BLOCK_SIZE)
    canopen.request_od(
        config[canopen.CONF_CANOPEN_ID],
        records=_OD_RECORDS,
        record_subs=_OD_RECORD_SUBS,
        handlers=_OD_HANDLERS,
    )
    cg.add(var.set_canopen(hub))
    if not config[CONF_REBOOT]:
        cg.add(var.set_reboot(False))

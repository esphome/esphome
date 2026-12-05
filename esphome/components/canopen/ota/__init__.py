"""`ota: - platform: canopen`: firmware download over CAN on the program download objects of CiA 302-3.

0x1F50 program data, 0x1F51 program control, 0x1F56 program identification (CRC32), 0x1F57 flash status. Only built
with this platform: nothing here is compiled for a node without it.
"""

import esphome.codegen as cg
from esphome.components import canopen
from esphome.components.ota import BASE_OTA_SCHEMA, OTAComponent, ota_to_code
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_HOST,
    PLATFORM_LN882X,
    PLATFORM_RP2,
    PLATFORM_RTL87XX,
)
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@mrk-its"]
DEPENDENCIES = ["canopen"]

# Platforms with an OTA flash backend (ota_backend_factory.h), as for `ota: - platform: esphome`, except LN882x (see
# _UNSAFE_PLATFORMS)
_SUPPORTED_PLATFORMS = [
    PLATFORM_ESP8266,
    PLATFORM_ESP32,
    PLATFORM_RP2,
    PLATFORM_BK72XX,
    PLATFORM_RTL87XX,
    PLATFORM_HOST,
]
# The image goes live before the host has checked its CRC and sent start. LN882x: the device image of a UF2 ends
# before its flasher blocks, so the byte the backend holds back until end() doesn't keep it incomplete, and its
# bootloader installs a complete download at the next reset.
_UNSAFE_PLATFORMS = {
    PLATFORM_LN882X: "a reset during an update would install the image before its CRC is checked",
}
# segments per SDO block when the hub's sdo_block_size isn't set: must fit the canbus platform's RX queue
DEFAULT_SDO_BLOCK_SIZE = 16
# the entries ProgramDownload::set_canopen() adds: 0x1F50 / 0x1F51 / 0x1F56 / 0x1F57, each subs 0 and 1, handlers
# on 0x1F50 and 0x1F51
_OD_RECORDS = 4
_OD_RECORD_SUBS = 2 * _OD_RECORDS
_OD_HANDLERS = 2

CANopenOTAComponent = canopen.ns.class_("CANopenOTAComponent", OTAComponent)


def _validate_platform(config: ConfigType) -> ConfigType:
    if (reason := _UNSAFE_PLATFORMS.get(CORE.target_platform)) is not None:
        raise cv.Invalid(
            f"ota canopen is not supported on {CORE.target_platform}: {reason}"
        )
    if CORE.target_platform not in _SUPPORTED_PLATFORMS:
        raise cv.Invalid(
            f"ota canopen is not supported on {CORE.target_platform} (no OTA backend)"
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CANopenOTAComponent),
            cv.GenerateID(canopen.CONF_CANOPEN_ID): cv.use_id(canopen.CANopenComponent),
        }
    )
    .extend(BASE_OTA_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA),
    _validate_platform,
)

# each entry adds the same program download objects to its hub's OD
_validate_one_per_hub = fv.unique_platform_key(
    domain="ota",
    platform="canopen",
    keys=(canopen.CONF_CANOPEN_ID,),
    message="Only one 'ota: - platform: canopen' per canopen component ({0})",
)


def _final_validate(config: ConfigType) -> ConfigType:
    # the program download objects are in the node's OD
    canopen.require_node_id(config[canopen.CONF_CANOPEN_ID], "ota canopen")
    return _validate_one_per_hub(config)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await ota_to_code(var, config)
    await cg.register_component(var, config)
    # no MD5: the ESP8266 backend checks the image by its structure instead
    cg.add_define("USE_OTA_WITHOUT_MD5")

    hub = await cg.get_variable(config[canopen.CONF_CANOPEN_ID])
    canopen.enable_sdo_block(DEFAULT_SDO_BLOCK_SIZE)
    canopen.request_od(
        config[canopen.CONF_CANOPEN_ID],
        records=_OD_RECORDS,
        record_subs=_OD_RECORD_SUBS,
        handlers=_OD_HANDLERS,
    )
    cg.add(var.set_canopen(hub))

import esphome.codegen as cg
from esphome.components.zigbee.const_esp32 import (
    CLUSTER_ID,
    DEVICE_TYPES_WITH_HELPER_CASES,
)
import esphome.config_validation as cv
from esphome.types import ConfigType

DOMAIN = "zigbee_compile_all_descriptors"
DEPENDENCIES = ["zigbee"]
CONFIG_SCHEMA = cv.Schema({})


async def to_code(config: ConfigType) -> None:
    for device_type in DEVICE_TYPES_WITH_HELPER_CASES:
        cg.add_define(f"USE_ZB_DEVICE_{device_type}")
    for cluster_id in CLUSTER_ID:
        cg.add_define(f"USE_ZB_CLUSTER_{cluster_id}")

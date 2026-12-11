import esphome.codegen as cg
from esphome.components import filesystem
import esphome.config_validation as cv
from esphome.const import PLATFORM_ESP32, PLATFORM_NRF52
from esphome.types import ConfigType

from . import add_library

CODEOWNERS = ["@clydebarrow"]

littlefs_ns = cg.esphome_ns.namespace("littlefs")
LittleFs = littlefs_ns.class_("LittleFs", filesystem.Filesystem)

# Only tested on ESP32 and nRF52 hardware so far
CONFIG_SCHEMA = cv.All(
    filesystem.filesystem_schema(LittleFs),
    cv.only_on([PLATFORM_ESP32, PLATFORM_NRF52]),
)
FINAL_VALIDATE_SCHEMA = filesystem.final_validate_filesystem


async def to_code(config: ConfigType) -> None:
    add_library()
    var = await filesystem.new_filesystem(config)
    await cg.register_component(var, config)

import esphome.codegen as cg
from esphome.components import filesystem
from esphome.types import ConfigType

from . import add_library

CODEOWNERS = ["@clydebarrow"]

littlefs_ns = cg.esphome_ns.namespace("littlefs")
LittleFs = littlefs_ns.class_("LittleFs", filesystem.Filesystem)

CONFIG_SCHEMA = filesystem.filesystem_schema(LittleFs)
FINAL_VALIDATE_SCHEMA = filesystem.final_validate_filesystem


async def to_code(config: ConfigType) -> None:
    add_library()
    var = await filesystem.new_filesystem(config)
    await cg.register_component(var, config)

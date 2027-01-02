import esphome.codegen as cg
from esphome.components import filesystem
from esphome.types import ConfigType

fakefs_ns = cg.esphome_ns.namespace("fakefs")
FakeFs = fakefs_ns.class_("FakeFs", filesystem.Filesystem)

CONFIG_SCHEMA = filesystem.filesystem_schema(FakeFs)


async def to_code(config: ConfigType) -> None:
    var = await filesystem.new_filesystem(config)
    await cg.register_component(var, config)

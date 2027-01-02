from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import cover
from esphome.const import DEVICE_CLASS_SHUTTER
from esphome.types import ConfigType

from .. import (
    CONF_HOMEMATICIP_DEVICE_ID,
    DEVICE_SCHEMA,
    STATUS,
    STATUS_PUBLISHER,
    final_validate_kind,
    homematicip_ns,
)

DEPENDENCIES = ["homematicip"]

HomematicIPCover = homematicip_ns.class_("HomematicIPCover", cover.Cover)

CONFIG_SCHEMA = cover.cover_schema(
    HomematicIPCover, device_class=DEVICE_CLASS_SHUTTER
).extend(DEVICE_SCHEMA)
FINAL_VALIDATE_SCHEMA = final_validate_kind("shutter")


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    # The device keeps its state, so there is nothing to restore
    var = await cover.new_cover(config, device, preferences=False)
    STATUS_PUBLISHER.add(device, parent_ref(var).on_status(STATUS))

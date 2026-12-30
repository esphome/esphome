from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import switch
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

HomematicIPSwitch = homematicip_ns.class_("HomematicIPSwitch", switch.Switch)

# The device keeps its state, so there is nothing to restore
CONFIG_SCHEMA = switch.switch_schema(
    HomematicIPSwitch, default_restore_mode="DISABLED"
).extend(DEVICE_SCHEMA)
FINAL_VALIDATE_SCHEMA = final_validate_kind("relay")


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    var = await switch.new_switch(config, device)
    STATUS_PUBLISHER.add(device, parent_ref(var).on_status(STATUS))

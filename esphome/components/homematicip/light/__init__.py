from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import light
import esphome.config_validation as cv
from esphome.const import CONF_EFFECTS
from esphome.types import ConfigType

from .. import (
    CONF_HOMEMATICIP_DEVICE_ID,
    DEVICE_SCHEMA,
    STATUS,
    STATUS_PUBLISHER,
    homematicip_ns,
)

DEPENDENCIES = ["homematicip"]

HomematicIPLight = homematicip_ns.class_("HomematicIPLight", light.LightOutput)

# The device keeps its state, so there is nothing to restore
CONFIG_SCHEMA = (
    light.light_schema(
        HomematicIPLight, light.LightType.BINARY, default_restore_mode="ALWAYS_OFF"
    )
    .extend(DEVICE_SCHEMA)
    .extend(
        {
            cv.Optional(CONF_EFFECTS): cv.invalid(
                "Effects would use up the airtime of the radio"
            )
        }
    )
)


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    var = await light.new_light(config, device)
    STATUS_PUBLISHER.add(device, parent_ref(var).on_status(STATUS))

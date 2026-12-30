from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import light
import esphome.config_validation as cv
from esphome.const import (
    CONF_EFFECTS,
    CONF_INITIAL_STATE,
    CONF_RESTORE_MODE,
    CONF_RESTORE_STATE,
)
from esphome.types import ConfigType

from .. import (
    CONF_HOMEMATICIP_DEVICE_ID,
    DEVICE_SCHEMA,
    KIND_RELAY,
    STATUS,
    STATUS_PUBLISHER,
    final_validate_kind,
    homematicip_ns,
)

DEPENDENCIES = ["homematicip"]

HomematicIPLight = homematicip_ns.class_("HomematicIPLight", light.LightOutput)

_RESTORE_KEYS = (CONF_INITIAL_STATE, CONF_RESTORE_MODE, CONF_RESTORE_STATE)

CONFIG_SCHEMA = (
    light.light_schema(HomematicIPLight, light.LightType.BINARY)
    .extend(DEVICE_SCHEMA)
    .extend(
        {
            cv.Optional(CONF_EFFECTS): cv.invalid(
                "Effects would use up the airtime of the radio"
            ),
            **cv.indexed_keys(
                _RESTORE_KEYS,
                cv.invalid(
                    "The device keeps its state, so this option has no effect here"
                ),
            ),
        }
    )
)
FINAL_VALIDATE_SCHEMA = final_validate_kind(KIND_RELAY)


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    var = await light.new_light(config, device)
    STATUS_PUBLISHER.add(device, parent_ref(var).on_status(STATUS))

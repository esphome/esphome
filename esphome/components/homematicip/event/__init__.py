from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import event
import esphome.config_validation as cv
from esphome.const import CONF_CHANNEL, CONF_MODEL, DEVICE_CLASS_BUTTON
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import (
    BUTTON_CHANNEL,
    BUTTON_PUBLISHER,
    CONF_HOMEMATICIP_DEVICE_ID,
    DEVICE_SCHEMA,
    IS_LONG,
    KIND_VALVES,
    MODELS,
    homematicip_ns,
)

DEPENDENCIES = ["homematicip"]

CONFIG_SCHEMA = (
    event.event_schema(event.Event, device_class=DEVICE_CLASS_BUTTON)
    .extend(DEVICE_SCHEMA)
    .extend({cv.Required(CONF_CHANNEL): cv.int_range(min=1, max=2)})
)


def _final_validate(config: ConfigType) -> None:
    model = fv.get_declaring_config(config[CONF_HOMEMATICIP_DEVICE_ID])[CONF_MODEL]
    if MODELS[model][0] == KIND_VALVES:  # Its first channels are valves
        raise cv.Invalid(f"'{model}' has no buttons", path=[CONF_HOMEMATICIP_DEVICE_ID])


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    var = await event.new_event(config, event_types=["press", "long_press"])
    cg.add(device.add_button(config[CONF_CHANNEL]))
    BUTTON_PUBLISHER.add(
        device,
        homematicip_ns.trigger_button(
            parent_ref(var),
            config[CONF_CHANNEL],
            BUTTON_CHANNEL,
            IS_LONG,
        ),
    )

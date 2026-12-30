from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import event
import esphome.config_validation as cv
from esphome.const import CONF_CHANNEL, DEVICE_CLASS_BUTTON
from esphome.types import ConfigType

from .. import (
    BUTTON_CHANNEL,
    BUTTON_PUBLISHER,
    CONF_HOMEMATICIP_DEVICE_ID,
    DEVICE_SCHEMA,
    IS_LONG,
    MODEL_PLUG,
    MODELS,
    final_model,
    homematicip_ns,
)

DEPENDENCIES = ["homematicip"]

CONFIG_SCHEMA = (
    event.event_schema(event.Event, device_class=DEVICE_CLASS_BUTTON)
    .extend(DEVICE_SCHEMA)
    .extend({cv.Required(CONF_CHANNEL): cv.int_range(min=1, max=2)})
)


def _final_validate(config: ConfigType) -> None:
    model = final_model(config)
    _, _, state_channel = MODELS[model]
    channel = config[CONF_CHANNEL]
    # The plug has a button, but refuses to be linked with it
    if model == MODEL_PLUG or channel >= state_channel:
        raise cv.Invalid(
            f"'{model}' does not report button {channel}", path=[CONF_CHANNEL]
        )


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

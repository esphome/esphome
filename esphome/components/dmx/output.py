import esphome.codegen as cg
from esphome.components import output
import esphome.config_validation as cv
from esphome.const import CONF_CHANNEL, CONF_ID
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import (
    CONF_DMX_ID,
    CONF_MODE,
    MODE_RX,
    MODE_TX,
    DMXComponent,
    register_channel_claims,
    validate_unique_channels,
)

DEPENDENCIES = ["dmx"]

CONFIG_SCHEMA = output.FLOAT_OUTPUT_SCHEMA.extend(
    {
        cv.Required(CONF_ID): cv.declare_id(output.ApplyFloatOutput),
        cv.GenerateID(CONF_DMX_ID): cv.use_id(DMXComponent),
        cv.Required(CONF_CHANNEL): cv.int_range(min=1, max=512),
    }
)


def _output_channel_claims(config):
    return [(config[CONF_CHANNEL], [CONF_CHANNEL])]


register_channel_claims("output", _output_channel_claims)


def _final_validate(config: ConfigType) -> ConfigType:
    hub_config = fv.get_declaring_config(config[CONF_DMX_ID])

    if hub_config.get(CONF_MODE, MODE_RX) != MODE_TX:
        raise cv.Invalid(
            "dmx output requires hub mode 'tx', not 'rx'",
            [CONF_DMX_ID],
        )

    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    _final_validate,
    validate_unique_channels,
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_DMX_ID])
    await output.sub_float_outputs(config, parent=hub).create(
        config, None, config[CONF_CHANNEL], apply="set_slot_level(index, state)"
    )

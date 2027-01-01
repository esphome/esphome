from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import valve
import esphome.config_validation as cv
from esphome.const import CONF_CHANNEL
from esphome.types import ConfigType

from .. import (
    CONF_HOMEMATICIP_DEVICE_ID,
    DEVICE_SCHEMA,
    KIND_VALVES,
    STATUS,
    STATUS_PUBLISHER,
    final_validate_kind,
    homematicip_ns,
)

DEPENDENCIES = ["homematicip"]

CONF_CLOSE_AFTER = "close_after"

HomematicIPValve = homematicip_ns.class_("HomematicIPValve", valve.Valve)

CONFIG_SCHEMA = (
    valve.valve_schema(HomematicIPValve)
    .extend(DEVICE_SCHEMA)
    .extend(
        {
            cv.Required(CONF_CHANNEL): cv.int_range(min=1, max=8),
            # The same position is only sent every 4 minutes. That has to restart the time, also if one is lost.
            cv.Optional(CONF_CLOSE_AFTER): cv.time_period_range(
                cv.positive_time_period_milliseconds, min="10min", max="24h"
            ),
        }
    )
)
FINAL_VALIDATE_SCHEMA = final_validate_kind(KIND_VALVES)


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    cg.add_define("USE_HOMEMATICIP_LEVELS")
    # The device keeps its state, so there is nothing to restore
    var = await valve.new_valve(config, device, config[CONF_CHANNEL], preferences=False)
    cg.add_optional(var.set_close_after, config.get(CONF_CLOSE_AFTER))
    STATUS_PUBLISHER.add(device, parent_ref(var).on_status(STATUS))

from esphome import automation
import esphome.codegen as cg
from esphome.components import cover
import esphome.config_validation as cv
from esphome.const import (
    CONF_ASSUMED_STATE,
    CONF_CLOSE_ACTION,
    CONF_CLOSE_DURATION,
    CONF_OPEN_ACTION,
    CONF_OPEN_DURATION,
    CONF_STOP_ACTION,
)
from esphome.types import ConfigType

from .. import time_based_ns

TimeBasedCover = time_based_ns.class_("TimeBasedCover", cover.Cover, cg.Component)

CONF_HAS_BUILT_IN_ENDSTOP = "has_built_in_endstop"
CONF_MANUAL_CONTROL = "manual_control"
CONF_RERUN_ACTION_WHILE_MOVING = "rerun_action_while_moving"

CONFIG_SCHEMA = (
    cover.cover_schema(TimeBasedCover)
    .extend(
        {
            cv.Required(CONF_STOP_ACTION): automation.validate_automation(single=True),
            cv.Required(CONF_OPEN_ACTION): automation.validate_automation(single=True),
            cv.Required(CONF_OPEN_DURATION): cv.positive_time_period_milliseconds,
            cv.Required(CONF_CLOSE_ACTION): automation.validate_automation(single=True),
            cv.Required(CONF_CLOSE_DURATION): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_HAS_BUILT_IN_ENDSTOP, default=False): cv.boolean,
            cv.Optional(CONF_MANUAL_CONTROL, default=False): cv.boolean,
            cv.Optional(CONF_ASSUMED_STATE, default=True): cv.boolean,
            cv.Optional(CONF_RERUN_ACTION_WHILE_MOVING, default=False): cv.boolean,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    var = await cover.new_cover(config)
    await cg.register_component(var, config)

    cg.add(
        var.set_stop_action(
            await automation.build_trigger_target([], config[CONF_STOP_ACTION])
        )
    )

    cg.add(var.set_open_duration(config[CONF_OPEN_DURATION]))
    cg.add(
        var.set_open_action(
            await automation.build_trigger_target([], config[CONF_OPEN_ACTION])
        )
    )

    cg.add(var.set_close_duration(config[CONF_CLOSE_DURATION]))
    cg.add(
        var.set_close_action(
            await automation.build_trigger_target([], config[CONF_CLOSE_ACTION])
        )
    )

    cg.add(var.set_has_built_in_endstop(config[CONF_HAS_BUILT_IN_ENDSTOP]))
    cg.add(var.set_manual_control(config[CONF_MANUAL_CONTROL]))
    cg.add(var.set_assumed_state(config[CONF_ASSUMED_STATE]))
    cg.add(var.set_rerun_action_while_moving(config[CONF_RERUN_ACTION_WHILE_MOVING]))

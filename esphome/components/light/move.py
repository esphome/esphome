"""The light.move and light.stop actions."""

from esphome import automation
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import (
    CONF_ATTRIBUTE,
    CONF_BRIGHTNESS_LIMITS,
    CONF_DIRECTION,
    CONF_DURATION,
    CONF_ID,
    CONF_MAX_BRIGHTNESS,
    CONF_MIN_BRIGHTNESS,
)
from esphome.core import ID
from esphome.cpp_generator import MockObj, TemplateArgsType
from esphome.types import ConfigType

from .automation import _called_with_args
from .types import LightState, light_ns

_MOVE_DIRECTIONS = {"UP": True, "DOWN": False}
_MOVE_BRIGHTNESS_LIMITS_SCHEMA = cv.Schema(
    {
        # Not dim_relative's 0%: a move up from off turns the light on at the minimum
        cv.Optional(CONF_MIN_BRIGHTNESS, default="1%"): cv.percentage,
        cv.Optional(CONF_MAX_BRIGHTNESS, default="100%"): cv.percentage,
    }
)


def _validate_brightness_limits(config: ConfigType) -> ConfigType:
    """Check that a brightness move's minimum is below its maximum."""
    if (limits := config.get(CONF_BRIGHTNESS_LIMITS)) is None:
        return config  # a color temperature move
    if limits[CONF_MIN_BRIGHTNESS] >= limits[CONF_MAX_BRIGHTNESS]:
        raise cv.Invalid(
            f"'{CONF_MIN_BRIGHTNESS}' must be below '{CONF_MAX_BRIGHTNESS}'",
            path=[CONF_BRIGHTNESS_LIMITS],
        )
    return config


_MOVE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(LightState),
        # A lambda returns true for UP: brightness up, or color temperature warmer (more mireds)
        cv.Required(CONF_DIRECTION): cv.templatable(
            cv.enum(_MOVE_DIRECTIONS, upper=True)
        ),
        # The time to cross 0-100%, whatever the limits, so a speed; a lambda returns ms, 0 or less changes at once
        cv.Optional(CONF_DURATION, default="5s"): cv.templatable(
            cv.All(
                cv.positive_not_null_time_period,
                cv.Range(max=cv.TimePeriod(milliseconds=2**31 - 1)),
                cv.positive_time_period_milliseconds,
            )
        ),
    }
)

LIGHT_MOVE_ACTION_SCHEMA = cv.All(
    cv.typed_schema(
        {
            "BRIGHTNESS": _MOVE_SCHEMA.extend(
                {
                    cv.Optional(
                        CONF_BRIGHTNESS_LIMITS, default={}
                    ): _MOVE_BRIGHTNESS_LIMITS_SCHEMA,
                }
            ),
            "COLOR_TEMPERATURE": _MOVE_SCHEMA,
        },
        key=CONF_ATTRIBUTE,
        default_type="BRIGHTNESS",
        upper=True,
        space="_",
    ),
    _validate_brightness_limits,
)


@automation.register_action(
    "light.move",
    automation.ApplyAction,
    LIGHT_MOVE_ACTION_SCHEMA,
    synchronous=True,
)
async def light_move_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    cg.add_define("USE_LIGHT_MOVE")
    light = automation.parent_ref(await cg.get_variable(config[CONF_ID]))
    move_args = [
        light,
        await _called_with_args(config[CONF_DIRECTION], args, cg.bool_),
        await _called_with_args(config[CONF_DURATION], args, cg.int32),
    ]
    if config[CONF_ATTRIBUTE] == "BRIGHTNESS":
        limits = config[CONF_BRIGHTNESS_LIMITS]
        move = light_ns.move_brightness(
            *move_args, limits[CONF_MIN_BRIGHTNESS], limits[CONF_MAX_BRIGHTNESS]
        )
    else:
        cg.add_define("USE_LIGHT_MOVE_COLOR_TEMPERATURE")
        move = light_ns.move_color_temperature(*move_args)
    return automation.apply_statements_action(
        action_id, template_arg, args, [f"{move};"]
    )


LIGHT_STOP_ACTION_SCHEMA = automation.maybe_simple_id(
    {
        cv.Required(CONF_ID): cv.use_id(LightState),
    }
)
_light_stop_builder = automation.apply_action_builder(
    "light.stop", LIGHT_STOP_ACTION_SCHEMA, automation.ApplyCall("stop_move()")
)


@automation.register_action(
    "light.stop",
    automation.ApplyAction,
    LIGHT_STOP_ACTION_SCHEMA,
    synchronous=True,
)
async def light_stop_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    # stop_move() is compiled in with USE_LIGHT_MOVE
    cg.add_define("USE_LIGHT_MOVE")
    return await _light_stop_builder(config, action_id, template_arg, args)

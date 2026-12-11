import esphome.codegen as cg
from esphome.components import output
from esphome.components.const import CONF_PWM
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_REVERSED
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import (
    CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID,
    DOMAIN,
    MOTOR_KEYS,
    M5StackUnit4EncoderMotor,
    motor_mode,
)

CONF_MOTOR = "motor"

CONFIG_SCHEMA = output.FLOAT_OUTPUT_SCHEMA.extend(
    {
        cv.Required(CONF_ID): cv.declare_id(output.ApplyFloatOutput),
        cv.GenerateID(CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID): cv.use_id(
            M5StackUnit4EncoderMotor
        ),
        cv.Required(CONF_MOTOR): cv.int_range(min=1, max=len(MOTOR_KEYS)),
        cv.Optional(CONF_REVERSED, default=False): cv.boolean,
    }
)

_unique_motor = output.final_validate_unique_channel(
    platform=DOMAIN, hub_key=CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID, channel_key=CONF_MOTOR
)


def _final_validate(config: ConfigType) -> ConfigType:
    hub_id = config[CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID]
    motor_key = MOTOR_KEYS[config[CONF_MOTOR] - 1]
    if (mode := motor_mode(hub_id, motor_key)) != CONF_PWM:
        raise cv.Invalid(
            f"The output needs '{motor_key}' of '{hub_id}' in mode '{CONF_PWM}', "
            + ("it is not declared" if mode is None else f"not '{mode}'"),
            path=[CONF_MOTOR],
        )
    # The number and the output would overwrite each other's duty
    numbers = fv.platform_entries(
        domain="number",
        platform=DOMAIN,
        match={CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID: hub_id},
    )
    if any(CONF_PWM in entry.get(motor_key, {}) for entry in numbers):
        raise cv.Invalid(
            f"'{motor_key}' of '{hub_id}' is already driven by a '{CONF_PWM}' number",
            path=[CONF_MOTOR],
        )
    return _unique_motor(config)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID])
    # The output level 0 to 1 is the duty 0 to 127, negated to turn the other way
    duty = "-state * 127.0f" if config[CONF_REVERSED] else "state * 127.0f"
    await output.sub_float_outputs(config, parent=hub).create(
        config, None, config[CONF_MOTOR] - 1, apply=f"write_target(index, {duty})"
    )

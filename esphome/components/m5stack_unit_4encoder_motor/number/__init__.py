import functools

import esphome.codegen as cg
from esphome.components import number
from esphome.components.const import CONF_PWM
import esphome.config_validation as cv
from esphome.const import CONF_POSITION, CONF_SPEED, ICON_ROTATE_RIGHT
from esphome.types import ConfigType

from .. import (
    CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID,
    MOTOR_KEYS,
    M5StackUnit4EncoderMotor,
    motor_mode,
)

# Each key is the target of the hub mode of the same name. A float holds every whole number up to 2^24, so the
# position stays exact.
TARGET_RANGES = {
    CONF_PWM: (-127, 127),
    CONF_SPEED: (-127, 127),
    CONF_POSITION: (-(2**24), 2**24),
}

MOTOR_NUMBERS_SCHEMA = cv.Schema(
    {
        cv.Optional(key): number.number_schema(
            number.ApplyNumber, icon=ICON_ROTATE_RIGHT
        )
        for key in TARGET_RANGES
    }
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID): cv.use_id(
            M5StackUnit4EncoderMotor
        ),
        **cv.indexed_keys(MOTOR_KEYS, MOTOR_NUMBERS_SCHEMA),
    }
)


def _final_validate(config: ConfigType) -> ConfigType:
    hub_id = config[CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID]
    for motor_key in MOTOR_KEYS:
        for key in config.get(motor_key, {}):
            if (mode := motor_mode(hub_id, motor_key)) != key:
                raise cv.Invalid(
                    f"'{key}' needs '{motor_key}' of '{hub_id}' in mode '{key}', "
                    + ("it is not declared" if mode is None else f"not '{mode}'"),
                    path=[motor_key, key],
                )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID])
    numbers = number.sub_numbers(config, parent=hub)
    for index, motor_key in enumerate(MOTOR_KEYS):
        for key, (low, high) in TARGET_RANGES.items():
            if (conf := config.get(motor_key, {}).get(key)) is None:
                continue
            await numbers.create(
                conf,
                functools.partial(hub.set_target_number, index),
                apply=f"write_target({index}, value)",
                publish="on_success",
                min_value=low,
                max_value=high,
                step=1,
            )

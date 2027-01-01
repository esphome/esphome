import esphome.codegen as cg
from esphome.components import light
import esphome.config_validation as cv
from esphome.const import CONF_OUTPUT_ID
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import (
    CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID,
    DOMAIN,
    M5StackUnit4EncoderMotor,
    m5stack_unit_4encoder_motor_ns,
)

M5StackUnit4EncoderMotorLight = m5stack_unit_4encoder_motor_ns.class_(
    "M5StackUnit4EncoderMotorLight", light.LightOutput
)

CONFIG_SCHEMA = light.light_schema(
    M5StackUnit4EncoderMotorLight, light.LightType.RGB
).extend(
    {
        cv.GenerateID(CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID): cv.use_id(
            M5StackUnit4EncoderMotor
        ),
    }
)

# The unit has a single LED
FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain="light",
    platform=DOMAIN,
    keys=(CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID,),
    message="'{0}' already has a light",
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_OUTPUT_ID])
    await light.register_light(var, config)
    await cg.register_parented(var, config[CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID])

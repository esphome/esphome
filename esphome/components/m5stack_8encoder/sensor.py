import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_CHANNEL,
    CONF_INITIAL_VALUE,
    CONF_MAX_VALUE,
    CONF_MIN_VALUE,
    ICON_ROTATE_RIGHT,
    STATE_CLASS_MEASUREMENT,
    UNIT_STEPS,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_M5STACK_8ENCODER_ID, DOMAIN, M5Stack8Encoder, m5stack_8encoder_ns

DEPENDENCIES = ["m5stack_8encoder"]
CONF_PUBLISH_INITIAL_VALUE = "publish_initial_value"
M5Stack8EncoderSensor = m5stack_8encoder_ns.class_(
    "M5Stack8EncoderSensor", sensor.Sensor
)


def validate_range(config: ConfigType) -> ConfigType:
    if config[CONF_MIN_VALUE] >= config[CONF_MAX_VALUE]:
        raise cv.Invalid("max_value must be greater than min_value")
    if CONF_INITIAL_VALUE not in config:
        config[CONF_INITIAL_VALUE] = min(
            max(0, config[CONF_MIN_VALUE]), config[CONF_MAX_VALUE]
        )
    elif (
        not config[CONF_MIN_VALUE]
        <= config[CONF_INITIAL_VALUE]
        <= config[CONF_MAX_VALUE]
    ):
        raise cv.Invalid("initial_value must be between min_value and max_value")
    return config


CONFIG_SCHEMA = cv.All(
    sensor.sensor_schema(
        M5Stack8EncoderSensor,
        accuracy_decimals=0,
        icon=ICON_ROTATE_RIGHT,
        unit_of_measurement=UNIT_STEPS,
        state_class=STATE_CLASS_MEASUREMENT,
    ).extend(
        {
            cv.GenerateID(CONF_M5STACK_8ENCODER_ID): cv.use_id(M5Stack8Encoder),
            cv.Required(CONF_CHANNEL): cv.int_range(min=1, max=8),
            cv.Optional(CONF_MIN_VALUE, default=-2147483648): cv.int_range(
                min=-2147483648, max=2147483647
            ),
            cv.Optional(CONF_MAX_VALUE, default=2147483647): cv.int_range(
                min=-2147483648, max=2147483647
            ),
            cv.Optional(CONF_INITIAL_VALUE): cv.int_range(
                min=-2147483648, max=2147483647
            ),
            cv.Optional(CONF_PUBLISH_INITIAL_VALUE, default=False): cv.boolean,
        }
    ),
    validate_range,
)


async def to_code(config: ConfigType) -> None:
    var = await sensor.new_sensor(config)
    parent = await cg.get_variable(config[CONF_M5STACK_8ENCODER_ID])
    cg.add(var.set_min_value(config[CONF_MIN_VALUE]))
    cg.add(var.set_max_value(config[CONF_MAX_VALUE]))
    cg.add(var.set_initial_value(config[CONF_INITIAL_VALUE]))
    cg.add(var.set_publish_initial_value(config[CONF_PUBLISH_INITIAL_VALUE]))
    cg.add(parent.set_encoder(config[CONF_CHANNEL] - 1, var))


FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain="sensor",
    platform=DOMAIN,
    keys=(CONF_M5STACK_8ENCODER_ID, CONF_CHANNEL),
    message="Each 8Encoder channel can only be configured once per hub",
)

import esphome.codegen as cg
from esphome.components import light
import esphome.config_validation as cv
from esphome.const import (
    CONF_COLD_WHITE_COLOR_TEMPERATURE,
    CONF_COLOR_INTERLOCK,
    CONF_DEFAULT_TRANSITION_LENGTH,
    CONF_GAMMA_CORRECT,
    CONF_MAX_VALUE,
    CONF_MIN_VALUE,
    CONF_OUTPUT_ID,
    CONF_SWITCH_DATAPOINT,
    CONF_WARM_WHITE_COLOR_TEMPERATURE,
)

from .. import CONF_TUYA_ID, Tuya, tuya_ns

DEPENDENCIES = ["tuya"]

CONF_DIMMER_DATAPOINT = "dimmer_datapoint"
CONF_MIN_VALUE_DATAPOINT = "min_value_datapoint"
CONF_COLOR_TEMPERATURE_DATAPOINT = "color_temperature_datapoint"
CONF_COLOR_TEMPERATURE_INVERT = "color_temperature_invert"
CONF_COLOR_TEMPERATURE_MAX_VALUE = "color_temperature_max_value"
CONF_RGB_DATAPOINT = "rgb_datapoint"
CONF_HSV_DATAPOINT = "hsv_datapoint"
CONF_COLOR_DATAPOINT = "color_datapoint"
CONF_COLOR_TYPE = "color_type"
CONF_COLOR_TYPE_LOWERCASE = "color_type_lowercase"

TuyaColorType = tuya_ns.enum("TuyaColorType")

COLOR_TYPES = TuyaColorType.options("RGB", "HSV", "RGBHSV")

TuyaLight = tuya_ns.class_("TuyaLight", light.LightOutput, cg.Component)


def validate_dimmer_range(config):
    """Reject dimmer ranges that would divide by zero or invert in the generated code.

    The brightness is mapped with ``value / max_value``, so ``max_value`` of 0 or
    below cannot produce a usable state, and ``max_value <= min_value`` has no
    usable span left between the two ends.
    """
    min_value = config.get(CONF_MIN_VALUE)
    max_value = config.get(CONF_MAX_VALUE)
    if min_value is not None and min_value < 0:
        raise cv.Invalid(
            f"min_value ({min_value}) cannot be negative; datapoint values are unsigned"
        )
    if max_value is not None and max_value <= 0:
        raise cv.Invalid(
            f"max_value ({max_value}) must be greater than 0; it scales the raw "
            "datapoint value down to a brightness"
        )
    if min_value is not None and max_value is not None and max_value <= min_value:
        raise cv.Invalid(
            f"max_value ({max_value}) must be greater than min_value ({min_value})"
        )
    color_temperature_max_value = config.get(CONF_COLOR_TEMPERATURE_MAX_VALUE)
    if color_temperature_max_value is not None and color_temperature_max_value <= 0:
        raise cv.Invalid(
            f"color_temperature_max_value ({color_temperature_max_value}) must be "
            "greater than 0; it scales the raw datapoint value down to a mired value"
        )
    return config


CONFIG_SCHEMA = cv.All(
    light.light_schema(TuyaLight, light.LightType.BRIGHTNESS_ONLY)
    .extend(
        {
            cv.GenerateID(CONF_TUYA_ID): cv.use_id(Tuya),
            cv.Optional(CONF_DIMMER_DATAPOINT): cv.uint8_t,
            cv.Optional(CONF_MIN_VALUE_DATAPOINT): cv.uint8_t,
            cv.Optional(CONF_SWITCH_DATAPOINT): cv.uint8_t,
            cv.Inclusive(CONF_COLOR_DATAPOINT, "color"): cv.uint8_t,
            cv.Inclusive(CONF_COLOR_TYPE, "color"): cv.enum(COLOR_TYPES, upper=True),
            cv.Optional(CONF_COLOR_TYPE_LOWERCASE, default=False): cv.boolean,
            cv.Optional(CONF_COLOR_INTERLOCK, default=False): cv.boolean,
            cv.Inclusive(
                CONF_COLOR_TEMPERATURE_DATAPOINT, "color_temperature"
            ): cv.uint8_t,
            cv.Optional(CONF_COLOR_TEMPERATURE_INVERT, default=False): cv.boolean,
            cv.Optional(CONF_MIN_VALUE): cv.int_,
            cv.Optional(CONF_MAX_VALUE): cv.int_,
            cv.Optional(CONF_COLOR_TEMPERATURE_MAX_VALUE): cv.int_,
            cv.Inclusive(
                CONF_COLD_WHITE_COLOR_TEMPERATURE, "color_temperature"
            ): cv.color_temperature,
            cv.Inclusive(
                CONF_WARM_WHITE_COLOR_TEMPERATURE, "color_temperature"
            ): cv.color_temperature,
            # Change the default gamma_correct and default transition length settings.
            # The Tuya MCU handles transitions and gamma correction on its own.
            cv.Optional(CONF_GAMMA_CORRECT, default=1.0): cv.positive_float,
            cv.Optional(
                CONF_DEFAULT_TRANSITION_LENGTH, default="0s"
            ): cv.positive_time_period_milliseconds,
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    cv.has_at_least_one_key(
        CONF_DIMMER_DATAPOINT,
        CONF_SWITCH_DATAPOINT,
        CONF_COLOR_DATAPOINT,
    ),
    validate_dimmer_range,
)


async def to_code(config):
    var = await cg.new_component(config, id_key=CONF_OUTPUT_ID)
    await light.register_light(var, config)

    cg.add_optional(var.set_dimmer_id, config.get(CONF_DIMMER_DATAPOINT))
    cg.add_optional(
        var.set_min_value_datapoint_id, config.get(CONF_MIN_VALUE_DATAPOINT)
    )
    cg.add_optional(var.set_switch_id, config.get(CONF_SWITCH_DATAPOINT))
    if CONF_COLOR_DATAPOINT in config:
        cg.add(var.set_color_id(config[CONF_COLOR_DATAPOINT]))
        cg.add(var.set_color_type(config[CONF_COLOR_TYPE]))
        cg.add(var.set_color_type_lowercase(config[CONF_COLOR_TYPE_LOWERCASE]))
    if CONF_COLOR_TEMPERATURE_DATAPOINT in config:
        cg.add(var.set_color_temperature_id(config[CONF_COLOR_TEMPERATURE_DATAPOINT]))
        cg.add(var.set_color_temperature_invert(config[CONF_COLOR_TEMPERATURE_INVERT]))

        cg.add(
            var.set_cold_white_temperature(config[CONF_COLD_WHITE_COLOR_TEMPERATURE])
        )
        cg.add(
            var.set_warm_white_temperature(config[CONF_WARM_WHITE_COLOR_TEMPERATURE])
        )
    cg.add_optional(var.set_min_value, config.get(CONF_MIN_VALUE))
    cg.add_optional(var.set_max_value, config.get(CONF_MAX_VALUE))
    cg.add_optional(
        var.set_color_temperature_max_value,
        config.get(CONF_COLOR_TEMPERATURE_MAX_VALUE),
    )

    cg.add(var.set_color_interlock(config[CONF_COLOR_INTERLOCK]))
    await cg.add_variable(var.set_tuya_parent, config[CONF_TUYA_ID])

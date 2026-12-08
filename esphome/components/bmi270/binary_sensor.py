import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_TYPE, DEVICE_CLASS_MOTION, ICON_VIBRATE
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_BMI270_ID, BMI270Component
from .motion import CONF_USE_LEGACY_CONFIG

AUTO_LOAD = ["bmi270"]

CONF_ANY_MOTION = "any_motion"
CONF_NO_MOTION = "no_motion"
CONF_SIGNIFICANT_MOTION = "significant_motion"
CONF_SINGLE_TAP = "single_tap"
CONF_DOUBLE_TAP = "double_tap"
CONF_TRIPLE_TAP = "triple_tap"

ICON_TAP = "mdi:gesture-tap"
ICON_DOUBLE_TAP = "mdi:gesture-double-tap"
ICON_VIBRATE_OFF = "mdi:vibrate-off"


def _parent_schema() -> cv.Schema:
    return cv.Schema({cv.GenerateID(CONF_BMI270_ID): cv.use_id(BMI270Component)})


def _generic_motion_schema():
    return binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_MOTION,
        icon=ICON_VIBRATE,
    ).extend(_parent_schema())


def _no_motion_schema():
    return binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_MOTION,
        icon=ICON_VIBRATE_OFF,
    ).extend(_parent_schema())


def _single_tap_schema():
    return binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_MOTION,
        icon=ICON_TAP,
    ).extend(_parent_schema())


def _multiple_tap_schema():
    return binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_MOTION,
        icon=ICON_DOUBLE_TAP,
    ).extend(_parent_schema())


CONFIG_SCHEMA = cv.typed_schema(
    {
        **{
            x: _generic_motion_schema()
            for x in (CONF_ANY_MOTION, CONF_SIGNIFICANT_MOTION)
        },
        CONF_NO_MOTION: _no_motion_schema(),
        CONF_SINGLE_TAP: _single_tap_schema(),
        **{x: _multiple_tap_schema() for x in (CONF_DOUBLE_TAP, CONF_TRIPLE_TAP)},
    }
)


def _final_validate(config: ConfigType) -> None:
    bmi270_config = fv.get_declaring_config(config[CONF_BMI270_ID])
    if bmi270_config.get(CONF_USE_LEGACY_CONFIG) is True and config[CONF_TYPE] in (
        CONF_SINGLE_TAP,
        CONF_DOUBLE_TAP,
        CONF_TRIPLE_TAP,
    ):
        raise cv.Invalid(
            "This binary sensor requires the parent bmi270's 'use_legacy_config' to be set to 'false'",
            path=[CONF_TYPE],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = await cg.get_variable(config[CONF_BMI270_ID])
    sensor_type = config[CONF_TYPE]
    if sensor_type in (
        CONF_ANY_MOTION,
        CONF_NO_MOTION,
        CONF_SIGNIFICANT_MOTION,
        CONF_SINGLE_TAP,
        CONF_DOUBLE_TAP,
        CONF_TRIPLE_TAP,
    ):
        sens = await binary_sensor.new_binary_sensor(config)
        data = MockObj("data")
        value_lambda = await cg.process_lambda(
            sens.publish_state(data),
            [(cg.bool_, str(data))],
        )
        cg.add(getattr(var, f"add_{sensor_type.lower()}_listener")(value_lambda))
    else:
        raise cv.Invalid(
            f'The type "{sensor_type}" is not recognized', path=[CONF_TYPE]
        )

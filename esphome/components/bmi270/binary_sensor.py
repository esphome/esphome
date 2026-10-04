import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_TYPE,
    DEVICE_CLASS_MOTION,
    ICON_VIBRATE,
)
from esphome.cpp_generator import MockObj

from . import CONF_BMI270_ID, BMI270Component

AUTO_LOAD = ["bmi270"]

ICON_VIBRATE_OFF = "mdi:vibrate-off"

CONF_ANY_MOTION = "any_motion"
CONF_NO_MOTION = "no_motion"
CONF_SIGNIFICANT_MOTION = "significant_motion"
CONF_SINGLE_TAP = "single_tap"
CONF_DOUBLE_TAP = "double_tap"
CONF_TRIPLE_TAP = "triple_tap"

SENSOR_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_BMI270_ID): cv.use_id(BMI270Component),
        cv.Optional(CONF_TYPE): cv.one_of(
            CONF_ANY_MOTION, CONF_NO_MOTION, CONF_SIGNIFICANT_MOTION,
            CONF_SINGLE_TAP, CONF_DOUBLE_TAP, CONF_TRIPLE_TAP,
        ),
    }
)

def _generic_motion_schema():
    return binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_MOTION,
        icon=ICON_VIBRATE,
    ).extend(SENSOR_SCHEMA)
def _no_motion_schema():
    return binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_MOTION,
        icon=ICON_VIBRATE_OFF,
    ).extend(SENSOR_SCHEMA)
def _single_tap_schema():
    return binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_MOTION,
        icon="mdi:gesture-tap",
    ).extend(SENSOR_SCHEMA)
def _multiple_tap_schema():
    return binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_MOTION,
        icon="mdi:gesture-double-tap",
    ).extend(SENSOR_SCHEMA)

CONFIG_SCHEMA = cv.typed_schema(
    {
        **{x: _generic_motion_schema() for x in (CONF_ANY_MOTION, CONF_SIGNIFICANT_MOTION)},
        CONF_NO_MOTION: _no_motion_schema(),
        CONF_SINGLE_TAP: _single_tap_schema(),
        **{x: _multiple_tap_schema() for x in (CONF_DOUBLE_TAP, CONF_TRIPLE_TAP)},
    }
)

async def to_code(config):
    var = await cg.get_variable(config[CONF_BMI270_ID])
    sensor_type = config[CONF_TYPE]
    if sensor_type in (
        CONF_ANY_MOTION, CONF_NO_MOTION, CONF_SIGNIFICANT_MOTION,
        CONF_SINGLE_TAP, CONF_DOUBLE_TAP, CONF_TRIPLE_TAP,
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
            f"The type \"{sensor_type}\" is not recognized", path=[CONF_TYPE]
        )

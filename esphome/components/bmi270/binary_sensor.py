from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_TYPE, DEVICE_CLASS_MOTION, ICON_VIBRATE
from esphome.types import ConfigType

from . import (
    CONF_BMI270_ID,
    FEATURE_ACTIVITY,
    FEATURE_STATUS,
    FEATURE_STATUS_PUBLISHER,
    BMI270Component,
)
from .motion import (
    CONF_ANY_MOTION,
    CONF_DOUBLE_TAP,
    CONF_NO_MOTION,
    CONF_SIGNIFICANT_MOTION,
    CONF_SINGLE_TAP,
    CONF_TRIPLE_TAP,
    INTERRUPTS_BOTH,
    INTERRUPTS_LEGACY,
)

AUTO_LOAD = ["bmi270"]

ICON_TAP = "mdi:gesture-tap"
ICON_DOUBLE_TAP = "mdi:gesture-double-tap"
ICON_VIBRATE_OFF = "mdi:vibrate-off"

# Tap sensors also check their bit of ORIENT_ACT
TAP_ACTIVITY = {CONF_SINGLE_TAP: 0x20, CONF_DOUBLE_TAP: 0x40, CONF_TRIPLE_TAP: 0x80}


def _schema(icon: str) -> cv.Schema:
    return binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_MOTION, icon=icon
    ).extend({cv.GenerateID(CONF_BMI270_ID): cv.use_id(BMI270Component)})


CONFIG_SCHEMA = cv.typed_schema(
    {
        CONF_ANY_MOTION: _schema(ICON_VIBRATE),
        CONF_SIGNIFICANT_MOTION: _schema(ICON_VIBRATE),
        CONF_NO_MOTION: _schema(ICON_VIBRATE_OFF),
        CONF_SINGLE_TAP: _schema(ICON_TAP),
        CONF_DOUBLE_TAP: _schema(ICON_DOUBLE_TAP),
        CONF_TRIPLE_TAP: _schema(ICON_DOUBLE_TAP),
    }
)


async def to_code(config: ConfigType) -> None:
    sensor_type = config[CONF_TYPE]
    var = await binary_sensor.new_binary_sensor(config)
    parent = await cg.get_variable(config[CONF_BMI270_ID])
    if (activity := TAP_ACTIVITY.get(sensor_type)) is not None:
        state = cg.RawExpression(
            f"({FEATURE_STATUS} & {INTERRUPTS_LEGACY['tap']:#04x}) != 0 && "
            f"({FEATURE_ACTIVITY} & {activity:#04x}) != 0"
        )
    else:
        state = cg.RawExpression(
            f"({FEATURE_STATUS} & {INTERRUPTS_BOTH[sensor_type]:#04x}) != 0"
        )
    FEATURE_STATUS_PUBLISHER.add(parent, parent_ref(var).publish_state(state))

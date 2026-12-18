from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import binary_sensor
from esphome.components.const import CONF_DOUBLE_TAP, CONF_TAP
from esphome.components.motion import ACCELERATION_G
import esphome.config_validation as cv
from esphome.const import (
    CONF_DURATION,
    CONF_THRESHOLD,
    CONF_TYPE,
    DEVICE_CLASS_MOTION,
    ICON_VIBRATE,
)
from esphome.core import HexInt
from esphome.cpp_generator import BinOpExpression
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
    CONF_AXES,
    CONF_NO_MOTION,
    CONF_SIGNIFICANT_MOTION,
    CONF_SINGLE_TAP,
    CONF_TRIPLE_TAP,
    INTERRUPTS,
    MOTION_DURATION_STEP_MS,
    TAP_ACTIVITY_SHIFT,
    TAPS,
    validate_axes,
)

AUTO_LOAD = ["bmi270"]

ICON_VIBRATE_OFF = "mdi:vibrate-off"
ICON_TAP = "mdi:gesture-tap"
ICON_DOUBLE_TAP = "mdi:gesture-double-tap"


def _duration_steps(value: cv.TimePeriod) -> cv.TimePeriod:
    if value.total_milliseconds % MOTION_DURATION_STEP_MS:
        raise cv.Invalid(f"Must be a multiple of {MOTION_DURATION_STEP_MS}ms")
    return value


DURATION = cv.All(
    cv.time_period_range(
        cv.positive_time_period_milliseconds, max=f"{8191 * MOTION_DURATION_STEP_MS}ms"
    ),
    _duration_steps,
)
THRESHOLD = cv.All(ACCELERATION_G, cv.float_range(max=1.0))


def _schema(
    icon: str,
    duration: str | None = None,
    axes: list[str] | None = None,
    threshold: str | None = None,
) -> cv.Schema:
    options = {}
    if duration is not None:
        options[cv.Optional(CONF_DURATION, default=duration)] = DURATION
    if axes is not None:
        options[cv.Optional(CONF_AXES, default=axes)] = validate_axes
    if threshold is not None:
        options[cv.Optional(CONF_THRESHOLD, default=threshold)] = THRESHOLD
    return (
        binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_MOTION, icon=icon)
        .extend({cv.GenerateID(CONF_BMI270_ID): cv.use_id(BMI270Component)})
        .extend(options)
    )


# Bosch's defaults
CONFIG_SCHEMA = cv.typed_schema(
    {
        CONF_ANY_MOTION: _schema(ICON_VIBRATE, "100ms", ["x", "y", "z"], "0.083g"),
        CONF_NO_MOTION: _schema(ICON_VIBRATE_OFF, "100ms", ["x", "y", "z"], "0.07g"),
        CONF_SIGNIFICANT_MOTION: _schema(ICON_VIBRATE, "5000ms"),
        # Tap settings come from the hub's tap block
        CONF_SINGLE_TAP: _schema(ICON_TAP),
        CONF_DOUBLE_TAP: _schema(ICON_DOUBLE_TAP),
        CONF_TRIPLE_TAP: _schema(ICON_DOUBLE_TAP),
    }
)


async def to_code(config: ConfigType) -> None:
    sensor_type = config[CONF_TYPE]
    var = await binary_sensor.new_binary_sensor(config)
    parent = await cg.get_variable(config[CONF_BMI270_ID])
    if (tap := TAPS.get(sensor_type)) is not None:
        activity = tap.enable << TAP_ACTIVITY_SHIFT
        state = BinOpExpression(
            (FEATURE_STATUS & HexInt(INTERRUPTS[CONF_TAP])) != 0,
            "&&",
            (FEATURE_ACTIVITY & HexInt(activity)) != 0,
        )
    else:
        state = (FEATURE_STATUS & HexInt(INTERRUPTS[sensor_type])) != 0
    FEATURE_STATUS_PUBLISHER.add(parent, parent_ref(var).publish_state(state))

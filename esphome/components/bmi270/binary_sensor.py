from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import binary_sensor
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
from esphome.types import ConfigType

from . import CONF_BMI270_ID, FEATURE_STATUS, FEATURE_STATUS_PUBLISHER, BMI270Component
from .motion import (
    CONF_ANY_MOTION,
    CONF_NO_MOTION,
    CONF_SIGNIFICANT_MOTION,
    INTERRUPTS,
    MOTION_DURATION_STEP_MS,
)

AUTO_LOAD = ["bmi270"]

ICON_VIBRATE_OFF = "mdi:vibrate-off"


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


def _schema(icon: str, duration: str, threshold: str | None = None) -> cv.Schema:
    options = {cv.Optional(CONF_DURATION, default=duration): DURATION}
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
        CONF_ANY_MOTION: _schema(ICON_VIBRATE, "100ms", "0.083g"),
        CONF_NO_MOTION: _schema(ICON_VIBRATE_OFF, "100ms", "0.07g"),
        CONF_SIGNIFICANT_MOTION: _schema(ICON_VIBRATE, "5000ms"),
    }
)


async def to_code(config: ConfigType) -> None:
    var = await binary_sensor.new_binary_sensor(config)
    parent = await cg.get_variable(config[CONF_BMI270_ID])
    state = (FEATURE_STATUS & HexInt(INTERRUPTS[config[CONF_TYPE]])) != 0
    FEATURE_STATUS_PUBLISHER.add(parent, parent_ref(var).publish_state(state))

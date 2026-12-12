import math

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
from esphome.types import ConfigType

from . import CONF_BMI270_ID, FEATURE_STATUS, FEATURE_STATUS_PUBLISHER, BMI270Component
from .motion import (
    CONF_ANY_MOTION,
    CONF_NO_MOTION,
    CONF_SIGNIFICANT_MOTION,
    INTERRUPTS,
    MOTION_FEATURES,
    get_hub,
)

AUTO_LOAD = ["bmi270"]

ICON_VIBRATE_OFF = "mdi:vibrate-off"

# Durations step in 20 ms over 13 bits, thresholds 0 to 1 g over 11 bits
DURATION_STEP_MS = 20
THRESHOLD_STEPS = 2047


def _duration_steps(value: cv.TimePeriod) -> cv.TimePeriod:
    if value.total_milliseconds % DURATION_STEP_MS:
        raise cv.Invalid(f"Must be a multiple of {DURATION_STEP_MS}ms")
    return value


DURATION = cv.All(
    cv.time_period_range(
        cv.positive_time_period_milliseconds, max=f"{8191 * DURATION_STEP_MS}ms"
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


def feature_words(config: ConfigType) -> tuple[int, int]:
    """The two register words that turn this sensor's feature on."""
    sensor_type = config[CONF_TYPE]
    feature = MOTION_FEATURES[sensor_type]
    threshold = math.floor(config.get(CONF_THRESHOLD, 0) * THRESHOLD_STEPS + 0.5)
    output = INTERRUPTS[sensor_type].bit_length()
    return (
        config[CONF_DURATION].total_milliseconds // DURATION_STEP_MS
        | feature.word1_flags,
        threshold | feature.enable | output << feature.output_shift,
    )


async def to_code(config: ConfigType) -> None:
    sensor_type = config[CONF_TYPE]
    var = await binary_sensor.new_binary_sensor(config)
    parent = await cg.get_variable(config[CONF_BMI270_ID])
    bit = INTERRUPTS[sensor_type]
    hub = get_hub(config[CONF_BMI270_ID])
    if sensor_type not in hub.interrupts:
        # Reaches INT_STATUS_0 only when mapped to a pin
        hub.int_map[0] |= bit
    cg.add(getattr(parent, f"set_{sensor_type}")(*feature_words(config)))
    state = cg.RawExpression(f"({FEATURE_STATUS} & {bit:#04x}) != 0")
    FEATURE_STATUS_PUBLISHER.add(parent, parent_ref(var).publish_state(state))

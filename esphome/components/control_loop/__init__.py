import logging
import math

import esphome.codegen as cg
from esphome.components import output, sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_LAMBDA,
    CONF_OUTPUT,
    CONF_PLATFORM,
    CONF_SENSOR,
    CONF_UPDATE_INTERVAL,
    SCHEDULER_DONT_RUN,
)
from esphome.core import TimePeriodMilliseconds
from esphome.cpp_generator import MockObj, MockObjClass
import esphome.final_validate as fv
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@tomwellnitz"]
DOMAIN = "control_loop"
IS_PLATFORM_COMPONENT = True

control_loop_ns = cg.esphome_ns.namespace("control_loop")
ControlLoop = control_loop_ns.class_("ControlLoop", cg.PollingComponent)

CONF_SETPOINT = "setpoint"
CONF_OUTPUT_EFFECT = "output_effect"
CONF_MIN_OUTPUT = "min_output"
CONF_MAX_OUTPUT = "max_output"
CONF_FAILURE_OUTPUT = "failure_output"
CONF_INITIAL_OUTPUT = "initial_output"
CONF_SENSOR_TIMEOUT = "sensor_timeout"

HOLD = "hold"
# Value: a larger output lowers the measurement.
OUTPUT_EFFECTS = {"raises": False, "lowers": True}

# Far beyond any sensible tuning; keeps the C++ arithmetic finite.
MAX_GAIN = 1e6


def seconds(value: cv.TimePeriod) -> float:
    # total_microseconds would drop a value given in ns (10000000000ns is 10 s).
    return value.total_nanoseconds / 1e9


def ms_at_most(value: float) -> int:
    """An upper limit in seconds as whole milliseconds: rounded to whole microseconds (which removes the float error
    of a value computed from round ones, 2.7499999999999996 becomes 2.75), then down. A check that compares whole
    milliseconds against it accepts the limit it suggests."""
    return round(value * 1e6) // 1000


def ms_text(ms: int) -> str:
    """Whole milliseconds as config text in seconds, without an exponent."""
    whole, rest = divmod(ms, 1000)
    return f"{whole}.{rest:03d}".rstrip("0").rstrip(".") + "s"


# A gain without sign (output_effect gives it).
gain_range = cv.float_range(min=0.0, max=MAX_GAIN)


def finite_float(value: object) -> float:
    """A number that is not NaN or infinite (cv.float_ takes 'nan' and 'inf')."""
    number = cv.float_(value)
    if not math.isfinite(number):
        raise cv.Invalid(f"Expected a finite number, got {number}")
    return number


def _period_ms(what: str) -> cv.All:
    """1 ms up to the longest PollingComponent interval. Unlike cv.poll_interval, without the never value: the loop
    must step, and the sensor timeout is compared with wrapping millisecond differences."""
    return cv.All(
        cv.time_period_range(cv.positive_time_period_milliseconds, min="1ms"),
        cv.Range(
            max=TimePeriodMilliseconds(milliseconds=cv.MAX_POLL_INTERVAL_MS),
            msg=f"{what} must be at most {cv.MAX_POLL_INTERVAL_MS}ms (about 24.8 days)",
        ),
    )


def _not_boolean(value: object) -> object:
    # YAML reads on/off/yes/no as booleans, which cv.percentage takes as 100% and 0%: too easy to get wrong.
    if isinstance(value, bool):
        raise cv.Invalid("Expected a percentage such as 0% or 100%")
    return value


output_percentage = cv.All(_not_boolean, cv.percentage)


def _failure_output(value: object) -> float | str:
    if isinstance(value, str) and value.strip().lower() == HOLD:
        return HOLD
    if isinstance(value, bool):
        raise cv.Invalid(f"Expected a percentage such as 0% or 100%, or '{HOLD}'")
    return output_percentage(value)


def validate_control_loop(config: ConfigType) -> ConfigType:
    """Checks of the settings every loop has; each platform adds its own after this one."""
    if config[CONF_MIN_OUTPUT] >= config[CONF_MAX_OUTPUT]:
        raise cv.Invalid(f"'{CONF_MIN_OUTPUT}' must be less than '{CONF_MAX_OUTPUT}'")
    return config


CONTROL_LOOP_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_SENSOR): cv.use_id(sensor.Sensor),
        cv.Required(CONF_SETPOINT): finite_float,
        cv.Required(CONF_OUTPUT_EFFECT): cv.enum(OUTPUT_EFFECTS, lower=True),
        cv.Required(CONF_OUTPUT): cv.use_id(output.FloatOutput),
        cv.Optional(CONF_MIN_OUTPUT, default=0.0): output_percentage,
        cv.Optional(CONF_MAX_OUTPUT, default=1.0): output_percentage,
        cv.Required(CONF_FAILURE_OUTPUT): _failure_output,
        cv.Optional(CONF_INITIAL_OUTPUT): output_percentage,
        cv.Optional(CONF_SENSOR_TIMEOUT): _period_ms("Timeout"),
        # No "never": the loop steps on its own interval.
        cv.Optional(CONF_UPDATE_INTERVAL, default="1s"): _period_ms("Interval"),
    }
).extend(cv.COMPONENT_SCHEMA)


def control_loop_schema(class_: MockObjClass) -> cv.Schema:
    """Settings every loop has; the platform adds its parameters, then runs validate_control_loop()."""
    return CONTROL_LOOP_SCHEMA.extend({cv.GenerateID(): cv.declare_id(class_)})


def output_sign(config: ConfigType) -> float:
    """Sign of the gains: negative if the output lowers the measurement."""
    return -1.0 if OUTPUT_EFFECTS[config[CONF_OUTPUT_EFFECT]] else 1.0


def warn(config: ConfigType, message: str) -> None:
    """Logs a warning with the loop's id, or without one its sensor."""
    name = config[CONF_ID].id if config[CONF_ID].is_manual else config[CONF_SENSOR]
    _LOGGER.warning("control_loop (%s): %s", name, message)


def sensor_interval(config: ConfigType) -> float | None:
    """Seconds between two updates of the loop's sensor; None if unknown (it publishes on events, or a hub polls it).
    Good for warnings only: filters and actions can make the sensor publish at other times."""
    full_config = fv.full_config.get()
    path = full_config.get_path_for_id(config[CONF_SENSOR])[:-1]
    # A sensor of a chip with several has the interval one level up, in the platform's entry.
    while len(path) >= 2:
        entry = full_config.get_config_for_path(path)
        if isinstance(entry, dict) and CONF_UPDATE_INTERVAL in entry:
            if entry.get(CONF_PLATFORM) == "template" and CONF_LAMBDA not in entry:
                return None  # published by actions; its interval does nothing
            interval = entry[CONF_UPDATE_INTERVAL]
            if interval.total_milliseconds == SCHEDULER_DONT_RUN:
                return None  # never
            return seconds(interval)
        path = path[:-1]
    return None


def final_validate(config: ConfigType) -> None:
    """FINAL_VALIDATE_SCHEMA of the platforms: no output driven by two loops, a timeout that fits the sensor."""
    own = config[CONF_ID].id
    out = config[CONF_OUTPUT].id
    for other in fv.full_config.get().get(DOMAIN, []):
        if other[CONF_ID].id != own and other[CONF_OUTPUT].id == out:
            raise cv.Invalid(
                f"'{out}' is also the '{CONF_OUTPUT}' of control_loop '{other[CONF_ID].id}': two loops would "
                "write the same output",
                path=[CONF_OUTPUT],
            )
    interval = sensor_interval(config)
    timeout = config.get(CONF_SENSOR_TIMEOUT)
    if interval is not None and timeout is not None and seconds(timeout) <= interval:
        warn(
            config,
            f"'{CONF_SENSOR_TIMEOUT}' {seconds(timeout):g}s is not longer than the '{CONF_UPDATE_INTERVAL}' "
            f"{interval:g}s of sensor '{config[CONF_SENSOR]}': the loop can go to FAULT between two values",
        )


async def new_control_loop(config: ConfigType) -> MockObj:
    """Creates the platform's loop with the settings every loop has; the platform registers the component."""
    var = cg.new_Pvariable(
        config[CONF_ID],
        await cg.get_variable(config[CONF_SENSOR]),
        await cg.get_variable(config[CONF_OUTPUT]),
    )
    cg.add(var.set_configured_setpoint(config[CONF_SETPOINT]))
    if OUTPUT_EFFECTS[config[CONF_OUTPUT_EFFECT]]:
        cg.add(var.set_output_lowers(True))
    cg.add(var.set_output_limits(config[CONF_MIN_OUTPUT], config[CONF_MAX_OUTPUT]))
    failure = config[CONF_FAILURE_OUTPUT]
    if failure != HOLD:
        cg.add(var.set_failure_output(failure))
    # Default: the failure output; with "hold" the lowest output.
    initial = config.get(
        CONF_INITIAL_OUTPUT, config[CONF_MIN_OUTPUT] if failure == HOLD else failure
    )
    cg.add(var.set_initial_output(initial))
    if (timeout := config.get(CONF_SENSOR_TIMEOUT)) is not None:
        cg.add(var.set_sensor_timeout(timeout.total_milliseconds))
    return var

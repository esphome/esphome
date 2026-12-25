import itertools
import logging
import math

import esphome.codegen as cg
from esphome.components import control_loop
import esphome.config_validation as cv
from esphome.const import (
    CONF_DELAY,
    CONF_GAIN,
    CONF_ID,
    CONF_SENSOR,
    CONF_UPDATE_INTERVAL,
)
from esphome.types import ConfigType

from . import adrc_ns

_LOGGER = logging.getLogger(__name__)

DEPENDENCIES = ["control_loop"]

ADRCLoop = adrc_ns.class_("ADRCLoop", control_loop.ControlLoop)

CONF_RESPONSE_TIME = "response_time"
CONF_OBSERVER_FACTOR = "observer_factor"

seconds = control_loop.seconds

# Largest allowed values by observer_factor, below the stability limits measured with the core in closed loop against
# an integrating plant. Both assume that the plant reacts up to twice as strongly as `gain` says. A run counts as
# unstable if its oscillation does not decay over hundreds of response times. To measure the dead time again, raise the
# slots in test_adrc.cpp (StableAtDelayLimitWithGainTimesTwo) until it fails; an entry stays below the first failure.
# Measured with a value taken in the step itself and a dead time in whole intervals. A sensor value up to one interval
# old and the rounding of `delay` use up the reserve that starts at the recommended values (WARN_*).
# - update_interval * wo, no dead time: allowed up to this. Unstable from 0.69 (observer_factor 2), 0.83 (3),
#   0.91 (4), 0.97 (5), 1.02 (6), 1.28 (8), stable up to 1.5 at 10; held at 0.7, where the table below ends.
MAX_H_WO = (
    (2, 0.68),
    (3, 0.7),
)
# - delay / response_time: allowed up to this, by observer_factor (rows) and update_interval * wo (columns), in
#   whole update intervals. Each entry is the smallest safe value around it, so the interpolation stays safe. With
#   the exact gain the limit is 1.3 or more.
DELAY_H_WO = (0.05, 0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7)
MAX_DELAY_PER_RESPONSE = (
    (2, (0.383, 0.366, 0.320, 0.262, 0.112, 0.091, 0.091, 0.091)),
    (3, (0.356, 0.356, 0.309, 0.250, 0.112, 0.091, 0.084, 0.084)),
    (4, (0.330, 0.330, 0.302, 0.250, 0.150, 0.091, 0.084, 0.084)),
    (5, (0.318, 0.306, 0.297, 0.233, 0.150, 0.143, 0.084, 0.084)),
    (6, (0.293, 0.287, 0.278, 0.225, 0.150, 0.143, 0.139, 0.139)),
    (8, (0.280, 0.270, 0.255, 0.220, 0.175, 0.143, 0.139, 0.139)),
    (10, (0.280, 0.270, 0.255, 0.220, 0.175, 0.159, 0.156, 0.156)),
)
# Above these the loop works, but with less margin or late: warning (for the dead time: this share of the limit).
WARN_H_WO = 0.4
WARN_DELAY_SHARE = 0.75
# The sensor's own interval times wo above this: warning. The loop reuses the last value, which acts like dead time.
# Without dead time, a plant that reacts twice as strongly as `gain` says oscillates from 2.1 (observer_factor 2) to 2.6
# (10). With a delay, half of the interval on top of it must also stay within MAX_DELAY_PER_RESPONSE.
WARN_SENSOR_H_WO = 1.0
# response_time / update_interval above this: each step changes the estimate by less than a float resolves next to the
# measured value, so the loop settles beside the setpoint, here by roughly 0.2 % of the measured value (more for values
# near 0 or a fast plant). Warning.
WARN_INTERVALS_PER_RESPONSE = 100_000
# Dead time buffer: one float per update interval, a static array sized at compile time.
MAX_DELAY_SLOTS = 1000


def _interpolate(points: tuple[tuple[float, float], ...], x: float) -> float:
    """Linear interpolation in a table of (x, value), held constant outside it."""
    if x <= points[0][0]:
        return points[0][1]
    for (x0, v0), (x1, v1) in itertools.pairwise(points):
        if x <= x1:
            return v0 + (v1 - v0) * (x - x0) / (x1 - x0)
    return points[-1][1]


def _delay_limit(factor: float, h_wo: float) -> float:
    """Limit of delay / response_time from MAX_DELAY_PER_RESPONSE, over observer_factor and update_interval * wo."""
    by_factor = tuple(
        (f, _interpolate(tuple(zip(DELAY_H_WO, row, strict=True)), h_wo))
        for f, row in MAX_DELAY_PER_RESPONSE
    )
    return _interpolate(by_factor, factor)


def _interval(config: ConfigType) -> float:
    return config[CONF_UPDATE_INTERVAL].total_milliseconds / 1000.0


def _delay_slots(config: ConfigType) -> int:
    """The delay in whole update intervals, rounded half up: one slot of the dead time buffer each. In whole
    nanoseconds, so that 1.5 intervals are 2 and not 1 from float error (and a delay given in ns is not lost)."""
    h_ns = config[CONF_UPDATE_INTERVAL].total_nanoseconds
    return (2 * config[CONF_DELAY].total_nanoseconds + h_ns) // (2 * h_ns)


def _delay_fits(
    buffered: float, h: float, factor: float, share: float, response: float
) -> bool:
    """The dead time is within share of its limit for this response_time (easier with a longer one)."""
    return buffered / response <= share * _delay_limit(factor, h * factor / response)


def _min_response_ms(buffered: float, h: float, factor: float, share: float) -> int:
    """Shortest response_time in whole milliseconds that _delay_fits(): a suggestion that passes the check itself."""
    low = math.floor(buffered * 1000.0)  # does not fit: every limit is below 1
    high = 2 * low + 1
    while not _delay_fits(buffered, h, factor, share, high / 1000.0):
        low, high = high, 2 * high
    while high - low > 1:
        middle = (low + high) // 2
        if _delay_fits(buffered, h, factor, share, middle / 1000.0):
            high = middle
        else:
            low = middle
    return high


def _ms_at_least(value: float) -> int:
    """A lower limit in seconds as whole milliseconds: rounded to whole microseconds, then up."""
    return -(-round(value * 1e6) // 1000)


def _check_interval(config: ConfigType) -> None:
    """Checks update_interval against response_time and observer_factor."""
    h = _interval(config)
    factor = config[CONF_OBSERVER_FACTOR]
    response = seconds(config[CONF_RESPONSE_TIME])
    wo = factor / response
    limit = _interpolate(MAX_H_WO, factor)
    # The interval limits in whole milliseconds, as their suggestions: with response_time 100s and observer_factor 4
    # the limit is 17.5s, and 17.5s passes (in float, 17.5 * 0.04 is a little above 0.7).
    max_ms = control_loop.ms_at_most(limit / wo)
    if max_ms < 1:
        raise cv.Invalid(
            f"'{CONF_RESPONSE_TIME}' must be at least {control_loop.ms_text(_ms_at_least(h * factor / limit))} "
            f"for this '{CONF_UPDATE_INTERVAL}' and '{CONF_OBSERVER_FACTOR}': even an '{CONF_UPDATE_INTERVAL}' of "
            "1ms would be too long for this one",
            path=[CONF_RESPONSE_TIME],
        )
    interval_ms = config[CONF_UPDATE_INTERVAL].total_milliseconds
    if interval_ms > max_ms:
        raise cv.Invalid(
            f"'{CONF_UPDATE_INTERVAL}' must be at most {control_loop.ms_text(max_ms)} for this '{CONF_RESPONSE_TIME}' "
            f"and '{CONF_OBSERVER_FACTOR}', otherwise the loop becomes unstable if the plant reacts twice as "
            f"strongly as '{CONF_GAIN}' says; use a shorter interval or a longer '{CONF_RESPONSE_TIME}'",
            path=[CONF_UPDATE_INTERVAL],
        )
    warn_ms = control_loop.ms_at_most(WARN_H_WO / wo)
    if interval_ms > warn_ms:
        # Below 1ms no interval would do: then a longer response_time (in whole ms, so that it ends the warning).
        recommended = (
            f"at most {control_loop.ms_text(warn_ms)}"
            if warn_ms >= 1
            else f"a '{CONF_RESPONSE_TIME}' of at least "
            f"{control_loop.ms_text(_ms_at_least(h * factor / WARN_H_WO))}"
        )
        control_loop.warn(
            config,
            f"'{CONF_UPDATE_INTERVAL}' {h:g}s is long for '{CONF_RESPONSE_TIME}' {response:g}s, the loop reacts late; "
            f"{recommended} is recommended",
        )
    min_ms = _ms_at_least(response / WARN_INTERVALS_PER_RESPONSE)
    if interval_ms < min_ms:
        control_loop.warn(
            config,
            f"'{CONF_UPDATE_INTERVAL}' {h:g}s is very short for '{CONF_RESPONSE_TIME}' {response:g}s, the loop loses "
            f"precision; at least {control_loop.ms_text(min_ms)} is recommended",
        )


def _check_delay(config: ConfigType) -> None:
    """Checks delay against update_interval, response_time and observer_factor."""
    h = _interval(config)
    factor = config[CONF_OBSERVER_FACTOR]
    response = seconds(config[CONF_RESPONSE_TIME])
    slots = _delay_slots(config)
    if slots < 1:
        raise cv.Invalid(
            f"'{CONF_DELAY}' must be at least half an '{CONF_UPDATE_INTERVAL}'",
            path=[CONF_DELAY],
        )
    if slots > MAX_DELAY_SLOTS:
        raise cv.Invalid(
            f"'{CONF_DELAY}' may be at most {MAX_DELAY_SLOTS} times '{CONF_UPDATE_INTERVAL}' (one value is kept "
            f"per interval); use a longer '{CONF_UPDATE_INTERVAL}'",
            path=[CONF_DELAY],
        )
    buffered = slots * h  # the dead time the loop works with: whole update intervals
    if not math.isclose(buffered, seconds(config[CONF_DELAY]), abs_tol=5e-4):
        _LOGGER.info(
            "control_loop (%s): '%s' %gs is rounded to %d update intervals (%gs)",
            config[CONF_SENSOR],
            CONF_DELAY,
            seconds(config[CONF_DELAY]),
            slots,
            buffered,
        )
    if not _delay_fits(buffered, h, factor, 1.0, response):
        raise cv.Invalid(
            f"'{CONF_RESPONSE_TIME}' must be at least "
            f"{control_loop.ms_text(_min_response_ms(buffered, h, factor, 1.0))} "
            f"for a "
            f"'{CONF_DELAY}' of {buffered:g}s with this '{CONF_UPDATE_INTERVAL}', otherwise the loop oscillates if "
            f"the plant reacts twice as strongly as '{CONF_GAIN}' says; "
            f"{control_loop.ms_text(_min_response_ms(buffered, h, factor, WARN_DELAY_SHARE))} or more is "
            f"recommended, and a shorter '{CONF_UPDATE_INTERVAL}' helps",
            path=[CONF_RESPONSE_TIME],
        )
    if not _delay_fits(buffered, h, factor, WARN_DELAY_SHARE, response):
        recommended = _min_response_ms(buffered, h, factor, WARN_DELAY_SHARE)
        control_loop.warn(
            config,
            f"'{CONF_RESPONSE_TIME}' {response:g}s is short for '{CONF_DELAY}' {buffered:g}s, which leaves little room "
            f"for a wrong '{CONF_GAIN}'; at least {control_loop.ms_text(recommended)} is recommended",
        )


def _validate_adrc(config: ConfigType) -> ConfigType:
    _check_interval(config)
    if CONF_DELAY in config:
        _check_delay(config)
    return config


CONFIG_SCHEMA = cv.All(
    control_loop.control_loop_schema(ADRCLoop).extend(
        {
            # Change of the measured value per second at 100 % output, without sign (output_effect gives it).
            cv.Required(CONF_GAIN): cv.float_range(
                min=0.0, max=control_loop.MAX_GAIN, min_included=False
            ),
            cv.Required(CONF_RESPONSE_TIME): cv.time_period_range(
                cv.positive_time_period, min="1ms"
            ),
            cv.Optional(CONF_OBSERVER_FACTOR, default=4.0): cv.float_range(
                min=2.0, max=10.0
            ),
            cv.Optional(CONF_DELAY): cv.time_period_range(
                cv.positive_time_period, min="1ms"
            ),
        }
    ),
    control_loop.validate_control_loop,
    _validate_adrc,
)


def _final_validate(config: ConfigType) -> None:
    control_loop.final_validate(config)
    interval = control_loop.sensor_interval(config)
    if interval is None:
        return
    h = _interval(config)
    factor = config[CONF_OBSERVER_FACTOR]
    response = seconds(config[CONF_RESPONSE_TIME])
    limit = WARN_SENSOR_H_WO * response / factor
    if CONF_DELAY in config:
        # Half of the interval on top of the delay must fit as well; a sensor as fast as the loop always does.
        spare = _delay_limit(factor, h * factor / response) * response
        limit = min(limit, max(2.0 * (spare - _delay_slots(config) * h), h))
    # In whole ms, as the suggestion; at least 1ms, since _check_interval() rejects shorter response times.
    max_ms = control_loop.ms_at_most(limit)
    if round(interval * 1000) > max_ms:
        control_loop.warn(
            config,
            f"sensor '{config[CONF_SENSOR]}' updates every {interval:g}s, which is long for these times: the loop can "
            f"oscillate if '{CONF_DELAY}' does not include half of that interval. If it does, ignore this; otherwise "
            f"at most {control_loop.ms_text(max_ms)} or a longer '{CONF_RESPONSE_TIME}' is recommended",
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = await control_loop.new_control_loop(config)
    await cg.register_component(var, config)
    sign = control_loop.output_sign(config)
    wc = 1.0 / seconds(config[CONF_RESPONSE_TIME])
    cg.add(
        var.set_gains(sign * config[CONF_GAIN], wc, config[CONF_OBSERVER_FACTOR] * wc)
    )
    if CONF_DELAY in config:
        slots = _delay_slots(config)
        buffer = cg.static_buffer(config[CONF_ID], cg.float_, slots)
        cg.add(var.set_delay(buffer, slots, _interval(config)))

import esphome.codegen as cg
from esphome.components import control_loop
import esphome.config_validation as cv
from esphome.const import CONF_SENSOR, CONF_UPDATE_INTERVAL
from esphome.types import ConfigType

from . import pid_loop_ns

DEPENDENCIES = ["control_loop"]

PIDLoop = pid_loop_ns.class_("PIDLoop", control_loop.ControlLoop)

CONF_KP = "kp"
CONF_KI = "ki"
CONF_KD = "kd"
CONF_TI = "ti"
CONF_TD = "td"
CONF_DERIVATIVE_FILTER = "derivative_filter"

ONE_OF_KI_TI = f"Use either '{CONF_KI}' or '{CONF_TI}', not both"
ONE_OF_KD_TD = f"Use either '{CONF_KD}' or '{CONF_TD}', not both"
MAX_GAIN = control_loop.MAX_GAIN
# The integral is skipped for steps longer than 0.5 * Ti (sensor gap). Steps come late at times (other components,
# Wi-Fi), so the interval must stay well below that.
MAX_INTERVAL_PER_TI = 0.25
# The same gap limit for a pure I controller, which has no Ti: in update intervals.
MAX_DT_PER_INTERVAL = 2.0
# But not below this (seconds): a busy main loop can delay every step of a very short interval by more than that, and
# then the integral would never act.
MIN_MAX_DT = 0.1

seconds = control_loop.seconds


def gains(config: ConfigType) -> tuple[float, float, float]:
    """kp, ki, kd of a PID loop's configuration, without sign (ti and td turned into ki and kd)."""
    kp = config[CONF_KP]
    ki = (
        kp / seconds(config[CONF_TI]) if CONF_TI in config else config.get(CONF_KI, 0.0)
    )
    kd = (
        kp * seconds(config[CONF_TD]) if CONF_TD in config else config.get(CONF_KD, 0.0)
    )
    return kp, ki, kd


def _validate_pid(config: ConfigType) -> ConfigType:
    kp = config[CONF_KP]
    if kp == 0 and (CONF_TI in config or CONF_TD in config):
        raise cv.Invalid(
            f"'{CONF_TI}' and '{CONF_TD}' are relative to '{CONF_KP}' and need kp > 0; use '{CONF_KI}'/'{CONF_KD}'"
        )
    kp, ki, kd = gains(config)
    if kp == 0 and ki == 0 and kd == 0:
        raise cv.Invalid("At least one of the gains must be greater than 0")
    # ki from ti and kd from td: the same limit as for the gains given directly.
    if ki > MAX_GAIN or kd > MAX_GAIN:
        raise cv.Invalid(
            f"ki = kp / ti and kd = kp * td must be at most {MAX_GAIN:g} (ki {ki:g}, kd {kd:g})"
        )
    if kd > 0 and kp == 0 and CONF_DERIVATIVE_FILTER not in config:
        raise cv.Invalid(
            f"A derivative without a proportional part needs '{CONF_DERIVATIVE_FILTER}'"
        )
    if kd == 0 and CONF_DERIVATIVE_FILTER in config:
        raise cv.Invalid(
            f"'{CONF_DERIVATIVE_FILTER}' needs '{CONF_KD}' or '{CONF_TD}' greater than 0",
            path=[CONF_DERIVATIVE_FILTER],
        )
    if kp > 0 and ki > 0:
        limit_ms = control_loop.ms_at_most(MAX_INTERVAL_PER_TI * kp / ki)
        if limit_ms < 1:
            raise cv.Invalid(
                f"The integral time ti = kp / ki ({kp / ki:g}s) must be at least 4ms, four of the shortest "
                f"'{CONF_UPDATE_INTERVAL}'"
            )
        if config[CONF_UPDATE_INTERVAL].total_milliseconds > limit_ms:
            raise cv.Invalid(
                f"'{CONF_UPDATE_INTERVAL}' must be at most {control_loop.ms_text(limit_ms)} (a quarter of the integral time ti = "
                f"{kp / ki:g}s), otherwise the integral does not act; or use a longer '{CONF_TI}' (smaller '{CONF_KI}'), "
                f"or '{CONF_KP}: 0' with '{CONF_KI}' for a purely integral controller",
                path=[CONF_UPDATE_INTERVAL],
            )
    return config


CONFIG_SCHEMA = cv.All(
    control_loop.control_loop_schema(PIDLoop).extend(
        {
            cv.Required(CONF_KP): control_loop.gain_range,
            cv.Exclusive(
                CONF_KI, "integral", msg=ONE_OF_KI_TI
            ): control_loop.gain_range,
            cv.Exclusive(
                CONF_TI, "integral", msg=ONE_OF_KI_TI
            ): cv.positive_not_null_time_period,
            cv.Exclusive(
                CONF_KD, "derivative", msg=ONE_OF_KD_TD
            ): control_loop.gain_range,
            cv.Exclusive(
                CONF_TD, "derivative", msg=ONE_OF_KD_TD
            ): cv.positive_time_period,
            cv.Optional(CONF_DERIVATIVE_FILTER): cv.positive_not_null_time_period,
        }
    ),
    control_loop.validate_control_loop,
    _validate_pid,
)


def _final_validate(config: ConfigType) -> None:
    control_loop.final_validate(config)
    kp, ki, _ = gains(config)
    interval = control_loop.sensor_interval(config)
    # A coarse check: how slow the sensor may be depends on the plant, but the integral must not run through its whole
    # time on one value.
    # In whole ms: with ti = 60s, kp / ki can be a little below 60.
    if (
        interval is not None
        and kp > 0
        and ki > 0
        and round(interval * 1000) > control_loop.ms_at_most(kp / ki)
    ):
        control_loop.warn(
            config,
            f"sensor '{config[CONF_SENSOR]}' updates every {interval:g}s, less often than the integral time ti = "
            f"{kp / ki:g}s: the loop can oscillate; use a shorter '{CONF_UPDATE_INTERVAL}' for the sensor or a longer "
            f"'{CONF_TI}'",
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = await control_loop.new_control_loop(config)
    await cg.register_component(var, config)
    sign = control_loop.output_sign(config)
    kp, ki, kd = gains(config)
    tf = seconds(f) if (f := config.get(CONF_DERIVATIVE_FILTER)) is not None else 0.0
    cg.add(var.set_gains(sign * kp, sign * ki, sign * kd, tf))
    if kp == 0 and ki > 0:
        # No Ti to derive the gap limit from: a step much later than planned is a sensor gap, not integrated.
        interval = config[CONF_UPDATE_INTERVAL].total_milliseconds / 1000.0
        cg.add(var.set_max_dt(max(MAX_DT_PER_INTERVAL * interval, MIN_MAX_DT)))

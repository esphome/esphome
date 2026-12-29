import esphome.codegen as cg
from esphome.components import control_loop
import esphome.config_validation as cv
from esphome.const import CONF_UPDATE_INTERVAL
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
# A step longer than 0.5 * Ti is integrated as 0.5 * Ti. Steps come late at times (other components, Wi-Fi), so the
# interval must stay well below that.
MAX_INTERVAL_PER_TI = 0.25
# The same step limit for a pure I controller, which has no Ti: in update intervals.
MAX_DT_PER_INTERVAL = 2.0
# But not below this (seconds): a busy main loop can delay every step of a very short interval by more than that, and
# then the integral would run slow.
MIN_MAX_DT = 0.1


def gains(config: ConfigType) -> tuple[float, float, float]:
    """kp, ki, kd of a PID loop's configuration, without sign (ti and td turned into ki and kd)."""
    kp = config[CONF_KP]
    if (ti := config.get(CONF_TI)) is not None:
        ki = kp / control_loop.seconds(ti)
    else:
        ki = config.get(CONF_KI, 0.0)
    if (td := config.get(CONF_TD)) is not None:
        kd = kp * control_loop.seconds(td)
    else:
        kd = config.get(CONF_KD, 0.0)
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
    if ki > control_loop.MAX_GAIN or kd > control_loop.MAX_GAIN:
        raise cv.Invalid(
            f"ki = kp / ti and kd = kp * td must be at most {control_loop.MAX_GAIN:g} (ki {ki:g}, kd {kd:g})"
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
                f"{kp / ki:g}s), otherwise the integral is capped and runs slow; or use a longer '{CONF_TI}' (smaller '{CONF_KI}'), "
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


FINAL_VALIDATE_SCHEMA = control_loop.final_validate


async def to_code(config: ConfigType) -> None:
    var = await control_loop.new_control_loop(config)
    await cg.register_component(var, config)
    sign = control_loop.output_sign(config)
    kp, ki, kd = gains(config)
    tf = (
        control_loop.seconds(f)
        if (f := config.get(CONF_DERIVATIVE_FILTER)) is not None
        else 0.0
    )
    max_dt = 0.0  # the core derives it from Ti
    if kp == 0 and ki > 0:
        # No Ti to derive the step limit from: a step much later than planned is integrated only up to the limit.
        interval = config[CONF_UPDATE_INTERVAL].total_milliseconds / 1000.0
        max_dt = max(MAX_DT_PER_INTERVAL * interval, MIN_MAX_DT)
    cg.add(var.set_gains(sign * kp, sign * ki, sign * kd, tf, max_dt))

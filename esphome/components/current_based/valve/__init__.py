from esphome import automation
import esphome.codegen as cg
from esphome.components import sensor, valve
import esphome.config_validation as cv
from esphome.const import (
    CONF_CLOSE_ACTION,
    CONF_CLOSE_DURATION,
    CONF_MAX_DURATION,
    CONF_OPEN_ACTION,
    CONF_OPEN_DURATION,
    CONF_STOP_ACTION,
)
from esphome.types import ConfigType

from ..cover import (
    CONF_CLOSE_MOVING_CURRENT_THRESHOLD,
    CONF_CLOSE_OBSTACLE_CURRENT_THRESHOLD,
    CONF_CLOSE_SENSOR,
    CONF_MALFUNCTION_ACTION,
    CONF_MALFUNCTION_DETECTION,
    CONF_OBSTACLE_ROLLBACK,
    CONF_OPEN_MOVING_CURRENT_THRESHOLD,
    CONF_OPEN_OBSTACLE_CURRENT_THRESHOLD,
    CONF_OPEN_SENSOR,
    CONF_START_SENSING_DELAY,
    current_based_ns,
)

CODEOWNERS = ["@tomwellnitz"]

# Not in the cover: how long the active current sensor may go without a reading while the motor runs.
CONF_SENSOR_TIMEOUT = "sensor_timeout"

CurrentBasedValve = current_based_ns.class_(
    "CurrentBasedValve", valve.Valve, cg.Component
)

# Default max_duration in halves of the longer run time (3 / 2 = 1.5), to stay in integer milliseconds.
MAX_DURATION_FACTOR: int = 3

MIN_SENSOR_TIMEOUT_MS: int = 100

_THRESHOLD = cv.float_range(min=0, min_included=False)


def _validate_limits(config: ConfigType) -> ConfigType:
    # An obstacle threshold at or below the moving threshold would report every run as blocked.
    for moving, obstacle in (
        (CONF_OPEN_MOVING_CURRENT_THRESHOLD, CONF_OPEN_OBSTACLE_CURRENT_THRESHOLD),
        (CONF_CLOSE_MOVING_CURRENT_THRESHOLD, CONF_CLOSE_OBSTACLE_CURRENT_THRESHOLD),
    ):
        if obstacle in config and config[obstacle] <= config[moving]:
            raise cv.Invalid(
                f"'{obstacle}' must be greater than '{moving}'", [obstacle]
            )
    # max_duration is the limit for a run into an end position whose current does not fall (no end switch, a sensor
    # that stopped reporting). It always applies: without a setting it is 1.5 times the longer run time. Below the run
    # time it would end every full run early.
    longest = max(config[CONF_OPEN_DURATION], config[CONF_CLOSE_DURATION])
    if CONF_MAX_DURATION not in config:
        config[CONF_MAX_DURATION] = cv.positive_time_period_milliseconds(
            f"{longest.total_milliseconds * MAX_DURATION_FACTOR // 2}ms"
        )
    elif config[CONF_MAX_DURATION] <= longest:
        raise cv.Invalid(
            f"'{CONF_MAX_DURATION}' must be longer than '{CONF_OPEN_DURATION}' and '{CONF_CLOSE_DURATION}'",
            [CONF_MAX_DURATION],
        )
    # The loop judges the age of a reading only every few ms; a shorter timeout would stop every run.
    if config[CONF_SENSOR_TIMEOUT].total_milliseconds < MIN_SENSOR_TIMEOUT_MS:
        raise cv.Invalid(
            f"'{CONF_SENSOR_TIMEOUT}' must be at least {MIN_SENSOR_TIMEOUT_MS}ms",
            [CONF_SENSOR_TIMEOUT],
        )
    return config


CONFIG_SCHEMA = cv.All(
    valve.valve_schema(CurrentBasedValve)
    .extend(
        {
            cv.Required(CONF_STOP_ACTION): automation.validate_automation(single=True),
            cv.Required(CONF_OPEN_SENSOR): cv.use_id(sensor.Sensor),
            cv.Required(CONF_OPEN_MOVING_CURRENT_THRESHOLD): _THRESHOLD,
            cv.Optional(CONF_OPEN_OBSTACLE_CURRENT_THRESHOLD): _THRESHOLD,
            cv.Required(CONF_OPEN_ACTION): automation.validate_automation(single=True),
            cv.Required(CONF_OPEN_DURATION): cv.positive_time_period_milliseconds,
            cv.Required(CONF_CLOSE_SENSOR): cv.use_id(sensor.Sensor),
            cv.Required(CONF_CLOSE_MOVING_CURRENT_THRESHOLD): _THRESHOLD,
            cv.Optional(CONF_CLOSE_OBSTACLE_CURRENT_THRESHOLD): _THRESHOLD,
            cv.Required(CONF_CLOSE_ACTION): automation.validate_automation(single=True),
            cv.Required(CONF_CLOSE_DURATION): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_OBSTACLE_ROLLBACK, default="10%"): cv.percentage,
            cv.Optional(CONF_MAX_DURATION): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_MALFUNCTION_DETECTION, default=True): cv.boolean,
            cv.Optional(CONF_MALFUNCTION_ACTION): automation.validate_automation(
                single=True
            ),
            cv.Optional(
                CONF_START_SENSING_DELAY, default="500ms"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(
                CONF_SENSOR_TIMEOUT, default="5s"
            ): cv.positive_time_period_milliseconds,
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    _validate_limits,
)


async def to_code(config: ConfigType) -> None:
    var = await valve.new_valve(config)
    await cg.register_component(var, config)

    cg.add(
        var.set_stop_action(
            await automation.build_trigger_target([], config[CONF_STOP_ACTION])
        )
    )

    await cg.add_variable(var.set_open_sensor, config[CONF_OPEN_SENSOR])
    cg.add(
        var.set_open_moving_current_threshold(
            config[CONF_OPEN_MOVING_CURRENT_THRESHOLD]
        )
    )
    cg.add_optional(
        var.set_open_obstacle_current_threshold,
        config.get(CONF_OPEN_OBSTACLE_CURRENT_THRESHOLD),
    )
    cg.add(var.set_open_duration(config[CONF_OPEN_DURATION]))
    cg.add(
        var.set_open_action(
            await automation.build_trigger_target([], config[CONF_OPEN_ACTION])
        )
    )

    await cg.add_variable(var.set_close_sensor, config[CONF_CLOSE_SENSOR])
    cg.add(
        var.set_close_moving_current_threshold(
            config[CONF_CLOSE_MOVING_CURRENT_THRESHOLD]
        )
    )
    cg.add_optional(
        var.set_close_obstacle_current_threshold,
        config.get(CONF_CLOSE_OBSTACLE_CURRENT_THRESHOLD),
    )
    cg.add(var.set_close_duration(config[CONF_CLOSE_DURATION]))
    cg.add(
        var.set_close_action(
            await automation.build_trigger_target([], config[CONF_CLOSE_ACTION])
        )
    )

    cg.add(var.set_obstacle_rollback(config[CONF_OBSTACLE_ROLLBACK]))
    cg.add(var.set_max_duration(config[CONF_MAX_DURATION]))
    cg.add(var.set_malfunction_detection(config[CONF_MALFUNCTION_DETECTION]))
    if (malfunction_action := config.get(CONF_MALFUNCTION_ACTION)) is not None:
        cg.add_define("USE_CURRENT_BASED_MALFUNCTION_TRIGGER")
        callback = await automation.build_trigger_callback(
            [], malfunction_action, params=[]
        )
        cg.add(var.set_on_malfunction(callback))
    cg.add(var.set_start_sensing_delay(config[CONF_START_SENSING_DELAY]))
    cg.add(var.set_sensor_timeout(config[CONF_SENSOR_TIMEOUT]))

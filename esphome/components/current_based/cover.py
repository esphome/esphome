import math

from esphome import automation
import esphome.codegen as cg
from esphome.components import cover, sensor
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

CONF_OPEN_SENSOR = "open_sensor"
CONF_OPEN_MOVING_CURRENT_THRESHOLD = "open_moving_current_threshold"
CONF_OPEN_OBSTACLE_CURRENT_THRESHOLD = "open_obstacle_current_threshold"

CONF_CLOSE_SENSOR = "close_sensor"
CONF_CLOSE_MOVING_CURRENT_THRESHOLD = "close_moving_current_threshold"
CONF_CLOSE_OBSTACLE_CURRENT_THRESHOLD = "close_obstacle_current_threshold"

CONF_OPEN_END_MARGIN = "open_end_margin"
CONF_REFERENCE_RUN_EVERY = "reference_run_every"

CONF_OBSTACLE_ROLLBACK = "obstacle_rollback"
CONF_MALFUNCTION_DETECTION = "malfunction_detection"
CONF_MALFUNCTION_ACTION = "malfunction_action"
CONF_START_SENSING_DELAY = "start_sensing_delay"
CONF_DIRECTION_CHANGE_WAIT_TIME = "direction_change_wait_time"

current_based_ns = cg.esphome_ns.namespace("current_based")
CurrentBasedCover = current_based_ns.class_(
    "CurrentBasedCover", cover.Cover, cg.Component
)

DEFAULT_REFERENCE_RUN_EVERY = 10


def _open_end(margin: float, open_duration: float, close_duration: float) -> float:
    """The open end in units of the position, where 1.0 is the early stop.

    The inverse of time_to_end_() in the C++ code: opening is taken as equally fast as closing near the open end and
    slower the further the cover is closed.
    """
    slower = open_duration - close_duration
    if close_duration != 0 and slower > 0:
        root = math.sqrt(close_duration**2 + 4.0 * slower * margin)
        part = 2.0 * margin / (close_duration + root)
    else:
        part = margin / open_duration
    return 1.0 / (1.0 - part)


def _validate_open_end_margin(config: ConfigType) -> ConfigType:
    if (margin := config.get(CONF_OPEN_END_MARGIN)) is None:
        if CONF_REFERENCE_RUN_EVERY in config:
            raise cv.Invalid(
                f"{CONF_REFERENCE_RUN_EVERY} requires {CONF_OPEN_END_MARGIN}",
                path=[CONF_REFERENCE_RUN_EVERY],
            )
    elif margin.total_milliseconds * 2 > config[CONF_OPEN_DURATION].total_milliseconds:
        raise cv.Invalid(
            f"{CONF_OPEN_END_MARGIN} must be at most half of {CONF_OPEN_DURATION}",
            path=[CONF_OPEN_END_MARGIN],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cover.cover_schema(CurrentBasedCover)
    .extend(
        {
            cv.Required(CONF_STOP_ACTION): automation.validate_automation(single=True),
            cv.Required(CONF_OPEN_SENSOR): cv.use_id(sensor.Sensor),
            cv.Required(CONF_OPEN_MOVING_CURRENT_THRESHOLD): cv.float_range(
                min=0, min_included=False
            ),
            cv.Optional(CONF_OPEN_OBSTACLE_CURRENT_THRESHOLD): cv.float_range(
                min=0, min_included=False
            ),
            cv.Required(CONF_OPEN_ACTION): automation.validate_automation(single=True),
            cv.Required(CONF_OPEN_DURATION): cv.positive_time_period_milliseconds,
            # Shorter than the scheduler and a relay need to switch off, the margin would have no effect
            cv.Optional(CONF_OPEN_END_MARGIN): cv.time_period_range(
                cv.positive_time_period_milliseconds, min="10ms"
            ),
            cv.Optional(CONF_REFERENCE_RUN_EVERY): cv.int_range(min=2, max=255),
            cv.Required(CONF_CLOSE_SENSOR): cv.use_id(sensor.Sensor),
            cv.Required(CONF_CLOSE_MOVING_CURRENT_THRESHOLD): cv.float_range(
                min=0, min_included=False
            ),
            cv.Optional(CONF_CLOSE_OBSTACLE_CURRENT_THRESHOLD): cv.float_range(
                min=0, min_included=False
            ),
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
                CONF_DIRECTION_CHANGE_WAIT_TIME, default="300ms"
            ): cv.positive_time_period_milliseconds,
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    _validate_open_end_margin,
)


async def to_code(config: ConfigType) -> None:
    var = await cover.new_cover(config)
    await cg.register_component(var, config)

    cg.add(
        var.set_stop_action(
            await automation.build_trigger_target(
                [], config[CONF_STOP_ACTION], stoppable=True
            )
        )
    )

    # OPEN
    await cg.add_variable(var.set_open_sensor, config[CONF_OPEN_SENSOR])
    cg.add(
        var.set_open_moving_current_threshold(
            config[CONF_OPEN_MOVING_CURRENT_THRESHOLD]
        )
    )
    if (
        open_obsticle_current_threshold := config.get(
            CONF_OPEN_OBSTACLE_CURRENT_THRESHOLD
        )
    ) is not None:
        cg.add(var.set_open_obstacle_current_threshold(open_obsticle_current_threshold))

    cg.add(var.set_open_duration(config[CONF_OPEN_DURATION]))
    cg.add(
        var.set_open_action(
            await automation.build_trigger_target(
                [], config[CONF_OPEN_ACTION], stoppable=True
            )
        )
    )

    # CLOSE
    await cg.add_variable(var.set_close_sensor, config[CONF_CLOSE_SENSOR])
    cg.add(
        var.set_close_moving_current_threshold(
            config[CONF_CLOSE_MOVING_CURRENT_THRESHOLD]
        )
    )
    if (
        close_obsticle_current_threshold := config.get(
            CONF_CLOSE_OBSTACLE_CURRENT_THRESHOLD
        )
    ) is not None:
        cg.add(
            var.set_close_obstacle_current_threshold(close_obsticle_current_threshold)
        )

    cg.add(var.set_close_duration(config[CONF_CLOSE_DURATION]))
    cg.add(
        var.set_close_action(
            await automation.build_trigger_target(
                [], config[CONF_CLOSE_ACTION], stoppable=True
            )
        )
    )

    cg.add(var.set_obstacle_rollback(config[CONF_OBSTACLE_ROLLBACK]))
    cg.add_optional(var.set_max_duration, config.get(CONF_MAX_DURATION))
    cg.add(var.set_malfunction_detection(config[CONF_MALFUNCTION_DETECTION]))
    if (malfunction_action := config.get(CONF_MALFUNCTION_ACTION)) is not None:
        cg.add_define("USE_CURRENT_BASED_MALFUNCTION_TRIGGER")
        callback = await automation.build_trigger_callback(
            [], malfunction_action, params=[]
        )
        cg.add(var.set_on_malfunction(callback))
    cg.add(var.set_start_sensing_delay(config[CONF_START_SENSING_DELAY]))
    cg.add(var.set_direction_change_wait_time(config[CONF_DIRECTION_CHANGE_WAIT_TIME]))
    if (open_end_margin := config.get(CONF_OPEN_END_MARGIN)) is not None:
        cg.add_define("USE_CURRENT_BASED_OPEN_END_MARGIN")
        open_end = _open_end(
            open_end_margin.total_milliseconds,
            config[CONF_OPEN_DURATION].total_milliseconds,
            config[CONF_CLOSE_DURATION].total_milliseconds,
        )
        reference_run_every = config.get(
            CONF_REFERENCE_RUN_EVERY, DEFAULT_REFERENCE_RUN_EVERY
        )
        cg.add(var.set_open_end(open_end, reference_run_every - 1))

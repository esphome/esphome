from esphome import automation
import esphome.codegen as cg
from esphome.components import binary_sensor, cover
import esphome.config_validation as cv
from esphome.const import (
    CONF_ASSUMED_STATE,
    CONF_CLOSE_ACTION,
    CONF_CLOSE_DURATION,
    CONF_CLOSE_ENDSTOP,
    CONF_MAX_DURATION,
    CONF_OPEN_ACTION,
    CONF_OPEN_DURATION,
    CONF_OPEN_ENDSTOP,
    CONF_STOP_ACTION,
    CONF_UPDATE_INTERVAL,
)
from esphome.types import ConfigType

CONF_OPEN_SENSOR = "open_sensor"
CONF_CLOSE_SENSOR = "close_sensor"
CONF_OPEN_OBSTACLE_SENSOR = "open_obstacle_sensor"
CONF_CLOSE_OBSTACLE_SENSOR = "close_obstacle_sensor"
CONF_HAS_BUILT_IN_ENDSTOP = "has_built_in_endstop"
CONF_INFER_ENDSTOP_FROM_MOVEMENT = "infer_endstop_from_movement"
CONF_DIRECTION_CHANGE_WAIT_TIME = "direction_change_wait_time"
CONF_ACCELERATION_WAIT_TIME = "acceleration_wait_time"
CONF_OVERSHOOT_DURATION = "overshoot_duration"
CONF_OBSTACLE_ROLLBACK = "obstacle_rollback"

feedback_ns = cg.esphome_ns.namespace("feedback")
FeedbackCover = feedback_ns.class_("FeedbackCover", cover.Cover, cg.Component)


def validate_infer_endstop(config: ConfigType) -> ConfigType:
    if config[CONF_INFER_ENDSTOP_FROM_MOVEMENT]:
        if not config[CONF_HAS_BUILT_IN_ENDSTOP]:
            raise cv.Invalid(
                f"{CONF_INFER_ENDSTOP_FROM_MOVEMENT} can only be set if {CONF_HAS_BUILT_IN_ENDSTOP} is also set"
            )

        if CONF_OPEN_SENSOR not in config:
            raise cv.Invalid(
                f"{CONF_INFER_ENDSTOP_FROM_MOVEMENT} cannot be set if movement sensors are not supplied"
            )

        if CONF_OPEN_ENDSTOP in config or CONF_CLOSE_ENDSTOP in config:
            raise cv.Invalid(
                f"{CONF_INFER_ENDSTOP_FROM_MOVEMENT} cannot be set if endstop sensors are supplied"
            )

    return config


CONFIG_FEEDBACK_COVER_BASE_SCHEMA = (
    cover.cover_schema(FeedbackCover)
    .extend(
        {
            cv.Required(CONF_STOP_ACTION): automation.validate_automation(single=True),
            cv.Required(CONF_OPEN_ACTION): automation.validate_automation(single=True),
            cv.Required(CONF_OPEN_DURATION): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_OPEN_ENDSTOP): cv.use_id(binary_sensor.BinarySensor),
            cv.Optional(CONF_OPEN_SENSOR): cv.use_id(binary_sensor.BinarySensor),
            cv.Optional(CONF_OPEN_OBSTACLE_SENSOR): cv.use_id(
                binary_sensor.BinarySensor
            ),
            cv.Required(CONF_CLOSE_ACTION): automation.validate_automation(single=True),
            cv.Required(CONF_CLOSE_DURATION): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_CLOSE_ENDSTOP): cv.use_id(binary_sensor.BinarySensor),
            cv.Optional(CONF_CLOSE_SENSOR): cv.use_id(binary_sensor.BinarySensor),
            cv.Optional(CONF_CLOSE_OBSTACLE_SENSOR): cv.use_id(
                binary_sensor.BinarySensor
            ),
            cv.Optional(CONF_MAX_DURATION): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_HAS_BUILT_IN_ENDSTOP, default=False): cv.boolean,
            cv.Optional(CONF_ASSUMED_STATE): cv.boolean,
            cv.Optional(
                CONF_UPDATE_INTERVAL, "1000ms"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_INFER_ENDSTOP_FROM_MOVEMENT, False): cv.boolean,
            cv.Optional(
                CONF_DIRECTION_CHANGE_WAIT_TIME
            ): cv.positive_time_period_milliseconds,
            cv.Optional(
                CONF_ACCELERATION_WAIT_TIME, "0s"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(
                CONF_OVERSHOOT_DURATION, "0s"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_OBSTACLE_ROLLBACK, default="10%"): cv.percentage,
        },
    )
    .extend(cv.COMPONENT_SCHEMA)
)


def validate_overshoot(config: ConfigType) -> ConfigType:
    if not config[CONF_OVERSHOOT_DURATION].total_milliseconds:
        return config
    if config[CONF_HAS_BUILT_IN_ENDSTOP]:
        raise cv.Invalid(
            f"{CONF_OVERSHOOT_DURATION} has no effect with {CONF_HAS_BUILT_IN_ENDSTOP}"
        )
    if CONF_OPEN_ENDSTOP in config and CONF_CLOSE_ENDSTOP in config:
        raise cv.Invalid(
            f"{CONF_OVERSHOOT_DURATION} has no effect when both endstop sensors are supplied"
        )
    return config


CONFIG_SCHEMA = cv.All(
    CONFIG_FEEDBACK_COVER_BASE_SCHEMA,
    cv.has_none_or_all_keys(CONF_OPEN_SENSOR, CONF_CLOSE_SENSOR),
    validate_infer_endstop,
    validate_overshoot,
)


async def _add_sensor(
    var: cg.MockObj, setter: str, sensor_id: object, method: str
) -> None:
    """Set the binary sensor if configured and send its state to the cover's ``method``."""
    if (sensor := await cg.add_variable(getattr(var, setter), sensor_id)) is not None:
        binary_sensor.register_state_listener(
            sensor, method=(var, FeedbackCover, method)
        )


async def to_code(config: ConfigType) -> None:
    var = await cover.new_cover(config)
    await cg.register_component(var, config)

    # start_direction_() records each action as the previous one before it
    # triggers it, so a stop from inside ends it
    cg.add(
        var.set_stop_action(
            await automation.build_trigger_target(
                [], config[CONF_STOP_ACTION], stoppable=True
            )
        )
    )
    cg.add(
        var.set_open_action(
            await automation.build_trigger_target(
                [], config[CONF_OPEN_ACTION], stoppable=True
            )
        )
    )
    cg.add(
        var.set_close_action(
            await automation.build_trigger_target(
                [], config[CONF_CLOSE_ACTION], stoppable=True
            )
        )
    )
    cg.add(var.set_open_duration(config[CONF_OPEN_DURATION]))
    cg.add(var.set_close_duration(config[CONF_CLOSE_DURATION]))

    if CONF_OPEN_ENDSTOP in config or CONF_CLOSE_ENDSTOP in config:
        cg.add_define("USE_FEEDBACK_COVER_ENDSTOP")
        await _add_sensor(
            var, "set_open_endstop", config.get(CONF_OPEN_ENDSTOP), "on_open_endstop"
        )
        await _add_sensor(
            var, "set_close_endstop", config.get(CONF_CLOSE_ENDSTOP), "on_close_endstop"
        )
    # validation requires both movement sensors or neither
    if CONF_OPEN_SENSOR in config:
        cg.add_define("USE_FEEDBACK_COVER_MOVEMENT")
        await _add_sensor(
            var, "set_open_sensor", config[CONF_OPEN_SENSOR], "on_open_feedback"
        )
        await _add_sensor(
            var, "set_close_sensor", config[CONF_CLOSE_SENSOR], "on_close_feedback"
        )
        cg.add(var.set_infer_endstop(config[CONF_INFER_ENDSTOP_FROM_MOVEMENT]))
    if CONF_OPEN_OBSTACLE_SENSOR in config or CONF_CLOSE_OBSTACLE_SENSOR in config:
        cg.add_define("USE_FEEDBACK_COVER_OBSTACLE")
        await _add_sensor(
            var,
            "set_open_obstacle_sensor",
            config.get(CONF_OPEN_OBSTACLE_SENSOR),
            "on_open_obstacle",
        )
        await _add_sensor(
            var,
            "set_close_obstacle_sensor",
            config.get(CONF_CLOSE_OBSTACLE_SENSOR),
            "on_close_obstacle",
        )
        cg.add(var.set_obstacle_rollback(config[CONF_OBSTACLE_ROLLBACK]))

    cg.add_optional(var.set_max_duration, config.get(CONF_MAX_DURATION))
    cg.add(var.set_has_built_in_endstop(config[CONF_HAS_BUILT_IN_ENDSTOP]))
    assumed_state = config.get(CONF_ASSUMED_STATE)
    if assumed_state is None:
        assumed_state = not (
            (CONF_CLOSE_ENDSTOP in config and CONF_OPEN_ENDSTOP in config)
            or config[CONF_INFER_ENDSTOP_FROM_MOVEMENT]
        )
    cg.add(var.set_assumed_state(assumed_state))
    cg.add(var.set_update_interval(config[CONF_UPDATE_INTERVAL]))
    cg.add_optional(
        var.set_direction_change_waittime, config.get(CONF_DIRECTION_CHANGE_WAIT_TIME)
    )
    cg.add(var.set_acceleration_wait_time(config[CONF_ACCELERATION_WAIT_TIME]))
    if (overshoot := config[CONF_OVERSHOOT_DURATION]).total_milliseconds:
        cg.add_define("USE_FEEDBACK_COVER_OVERSHOOT")
        cg.add(var.set_overshoot_duration(overshoot))

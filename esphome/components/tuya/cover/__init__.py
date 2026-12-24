import esphome.codegen as cg
from esphome.components import cover
import esphome.config_validation as cv
from esphome.const import CONF_MAX_VALUE, CONF_MIN_VALUE, CONF_RESTORE_MODE

from .. import CONF_TUYA_ID, Tuya, tuya_ns

DEPENDENCIES = ["tuya"]

CONF_CONTROL_DATAPOINT = "control_datapoint"
CONF_DIRECTION_DATAPOINT = "direction_datapoint"
CONF_POSITION_DATAPOINT = "position_datapoint"
CONF_POSITION_REPORT_DATAPOINT = "position_report_datapoint"
CONF_INVERT_POSITION = "invert_position"
CONF_INVERT_POSITION_REPORT = "invert_position_report"

TuyaCover = tuya_ns.class_("TuyaCover", cover.Cover, cg.Component)

TuyaCoverRestoreMode = tuya_ns.enum("TuyaCoverRestoreMode")
RESTORE_MODES = TuyaCoverRestoreMode.options(
    "NO_RESTORE", "RESTORE", "RESTORE_AND_CALL", prefix="COVER_"
)


def validate_range(config):
    # The position maps with (raw - min_value) / (max_value - min_value), so an
    # empty range divides by zero and a negative min_value underflows the
    # unsigned position arithmetic.
    if config[CONF_MIN_VALUE] < 0:
        raise cv.Invalid(
            f"min_value ({config[CONF_MIN_VALUE]}) cannot be negative; datapoint values are unsigned"
        )
    if config[CONF_MAX_VALUE] == config[CONF_MIN_VALUE]:
        raise cv.Invalid(
            f"min_value ({config[CONF_MIN_VALUE]}) cannot equal max_value ({config[CONF_MAX_VALUE]}); "
            "the position divides by their difference"
        )
    if config[CONF_MIN_VALUE] > config[CONF_MAX_VALUE]:
        raise cv.Invalid(
            f"min_value ({config[CONF_MIN_VALUE]}) cannot be greater than max_value ({config[CONF_MAX_VALUE]})"
        )
    return config


CONFIG_SCHEMA = cv.All(
    cover.cover_schema(TuyaCover)
    .extend(
        {
            cv.GenerateID(CONF_TUYA_ID): cv.use_id(Tuya),
            cv.Optional(CONF_CONTROL_DATAPOINT): cv.uint8_t,
            cv.Optional(CONF_DIRECTION_DATAPOINT): cv.uint8_t,
            cv.Required(CONF_POSITION_DATAPOINT): cv.uint8_t,
            cv.Optional(CONF_POSITION_REPORT_DATAPOINT): cv.uint8_t,
            cv.Optional(CONF_MIN_VALUE, default=0): cv.int_,
            cv.Optional(CONF_MAX_VALUE, default=100): cv.int_,
            cv.Optional(CONF_INVERT_POSITION, default=False): cv.boolean,
            cv.Optional(CONF_INVERT_POSITION_REPORT, default=False): cv.boolean,
            cv.Optional(CONF_RESTORE_MODE, default="RESTORE"): cv.enum(
                RESTORE_MODES, upper=True
            ),
        },
    )
    .extend(cv.COMPONENT_SCHEMA),
    validate_range,
)


async def to_code(config):
    var = await cover.new_cover(
        config, preferences=config[CONF_RESTORE_MODE] != "NO_RESTORE"
    )
    await cg.register_component(var, config)

    cg.add_optional(var.set_control_id, config.get(CONF_CONTROL_DATAPOINT))
    cg.add_optional(var.set_direction_id, config.get(CONF_DIRECTION_DATAPOINT))
    cg.add(var.set_position_id(config[CONF_POSITION_DATAPOINT]))
    cg.add_optional(
        var.set_position_report_id, config.get(CONF_POSITION_REPORT_DATAPOINT)
    )
    cg.add(var.set_min_value(config[CONF_MIN_VALUE]))
    cg.add(var.set_max_value(config[CONF_MAX_VALUE]))
    cg.add(var.set_invert_position(config[CONF_INVERT_POSITION]))
    cg.add(var.set_invert_position_report(config[CONF_INVERT_POSITION_REPORT]))
    cg.add(var.set_restore_mode(config[CONF_RESTORE_MODE]))
    await cg.add_variable(var.set_tuya_parent, config[CONF_TUYA_ID])

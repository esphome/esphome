import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_MAX_VALUE,
    CONF_MIN_VALUE,
    CONF_MODE,
    CONF_RESTORE_VALUE,
    CONF_STEP,
    ENTITY_CATEGORY_CONFIG,
    UNIT_PERCENT,
)
from esphome.types import ConfigType

from .. import CONF_BL0940_ID, bl0940_ns
from ..sensor import BL0940

# Define calibration types
CONF_CURRENT_CALIBRATION = "current_calibration"
CONF_VOLTAGE_CALIBRATION = "voltage_calibration"
CONF_POWER_CALIBRATION = "power_calibration"
CONF_ENERGY_CALIBRATION = "energy_calibration"

BL0940CalibrationRestore = bl0940_ns.class_("BL0940CalibrationRestore", cg.Component)


def validate_min_max(config: ConfigType) -> ConfigType:
    if config[CONF_MAX_VALUE] <= config[CONF_MIN_VALUE]:
        raise cv.Invalid("max_value must be greater than min_value")
    return config


CALIBRATION_SCHEMA = cv.All(
    number.number_schema(
        number.ApplyNumber,
        entity_category=ENTITY_CATEGORY_CONFIG,
        unit_of_measurement=UNIT_PERCENT,
    ).extend(
        {
            cv.Optional(CONF_MODE, default="BOX"): cv.enum(number.NUMBER_MODES),
            cv.Optional(CONF_MAX_VALUE, default=10): cv.All(
                cv.float_, cv.Range(max=50)
            ),
            cv.Optional(CONF_MIN_VALUE, default=-10): cv.All(
                cv.float_, cv.Range(min=-50)
            ),
            cv.Optional(CONF_STEP, default=0.1): cv.positive_float,
            cv.Optional(CONF_RESTORE_VALUE): cv.boolean,
        }
    ),
    validate_min_max,
)

# Configuration schema for BL0940 numbers
CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(BL0940CalibrationRestore),
        cv.GenerateID(CONF_BL0940_ID): cv.use_id(BL0940),
        cv.Optional(CONF_CURRENT_CALIBRATION): CALIBRATION_SCHEMA,
        cv.Optional(CONF_VOLTAGE_CALIBRATION): CALIBRATION_SCHEMA,
        cv.Optional(CONF_POWER_CALIBRATION): CALIBRATION_SCHEMA,
        cv.Optional(CONF_ENERGY_CALIBRATION): CALIBRATION_SCHEMA,
    }
)


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_BL0940_NUMBER")
    # The hub stores the values and a restore Component loads them; restore_value is accepted but always on, as before
    numbers = number.sub_numbers(config, parent=config[CONF_BL0940_ID])
    slot_mask = 0
    for slot, key in enumerate(
        (
            CONF_CURRENT_CALIBRATION,
            CONF_VOLTAGE_CALIBRATION,
            CONF_POWER_CALIBRATION,
            CONF_ENERGY_CALIBRATION,
        )
    ):
        if (conf := config.get(key)) is not None:
            await numbers(
                key,
                apply="apply_calibration(entity, value)",
                min_value=conf[CONF_MIN_VALUE],
                max_value=conf[CONF_MAX_VALUE],
                step=conf[CONF_STEP],
            )
            slot_mask |= 1 << slot
    if slot_mask:
        hub = await cg.get_variable(config[CONF_BL0940_ID])
        restore = cg.new_Pvariable(config[CONF_ID], hub, slot_mask)
        await cg.register_component(restore, {})

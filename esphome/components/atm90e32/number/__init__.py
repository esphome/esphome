import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_MAX_VALUE,
    CONF_MIN_VALUE,
    CONF_MODE,
    CONF_REFERENCE_VOLTAGE,
    CONF_STEP,
    ENTITY_CATEGORY_CONFIG,
    UNIT_AMPERE,
    UNIT_VOLT,
)
from esphome.types import ConfigType

from .. import PHASES, atm90e32_ns
from ..sensor import ATM90E32Component

ATM90E32Number = atm90e32_ns.class_(
    "ATM90E32Number", number.Number, cg.Parented.template(ATM90E32Component)
)

CONF_REFERENCE_CURRENT = "reference_current"


def validate_number_range(config):
    """Reject ranges the Home Assistant number entity cannot render.

    An empty or inverted span has no usable value in between and a non-positive
    step cannot step at all, which shows up as a broken entity at runtime
    instead of a config error.
    """
    if config[CONF_MAX_VALUE] <= config[CONF_MIN_VALUE]:
        raise cv.Invalid(
            f"max_value ({config[CONF_MAX_VALUE]}) must be greater than "
            f"min_value ({config[CONF_MIN_VALUE]})"
        )
    # not (step > 0) also catches NaN, which every comparison lets through
    if not config[CONF_STEP] > 0:
        raise cv.Invalid(
            f"step ({config[CONF_STEP]}) must be greater than 0; the entity "
            "cannot step between values"
        )
    return config


REFERENCE_VOLTAGE_PHASE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_MODE, default="box"): cv.string,
            cv.Optional(CONF_MIN_VALUE, default=100.0): cv.float_,
            cv.Optional(CONF_MAX_VALUE, default=260.0): cv.float_,
            cv.Optional(CONF_STEP, default=0.1): cv.float_,
        }
    ).extend(
        number.number_schema(
            class_=ATM90E32Number,
            unit_of_measurement=UNIT_VOLT,
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon="mdi:power-plug",
        )
    ),
    validate_number_range,
)


REFERENCE_CURRENT_PHASE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_MODE, default="box"): cv.string,
            cv.Optional(CONF_MIN_VALUE, default=1.0): cv.float_,
            cv.Optional(CONF_MAX_VALUE, default=200.0): cv.float_,
            cv.Optional(CONF_STEP, default=0.1): cv.float_,
        }
    ).extend(
        number.number_schema(
            class_=ATM90E32Number,
            unit_of_measurement=UNIT_AMPERE,
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon="mdi:home-lightning-bolt",
        )
    ),
    validate_number_range,
)


REFERENCE_VOLTAGE_SCHEMA = cv.Schema(
    cv.indexed_keys(PHASES, REFERENCE_VOLTAGE_PHASE_SCHEMA)
)

REFERENCE_CURRENT_SCHEMA = cv.Schema(
    cv.indexed_keys(PHASES, REFERENCE_CURRENT_PHASE_SCHEMA)
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ID): cv.use_id(ATM90E32Component),
        cv.Optional(CONF_REFERENCE_VOLTAGE): REFERENCE_VOLTAGE_SCHEMA,
        cv.Optional(CONF_REFERENCE_CURRENT): REFERENCE_CURRENT_SCHEMA,
    }
)


async def to_code(config: ConfigType) -> None:
    parent = await cg.get_variable(config[CONF_ID])

    if voltage_cfg := config.get(CONF_REFERENCE_VOLTAGE):
        voltage_objs = [None, None, None]

        for i, key in enumerate(PHASES):
            if validated := voltage_cfg.get(key):
                obj = await number.new_number(
                    validated,
                    min_value=validated["min_value"],
                    max_value=validated["max_value"],
                    step=validated["step"],
                )
                await cg.register_parented(obj, parent)
                voltage_objs[i] = obj

        # Inherit from A → B/C if only A defined
        if voltage_objs[0] is not None:
            for i in range(3):
                if voltage_objs[i] is None:
                    voltage_objs[i] = voltage_objs[0]

        for i, obj in enumerate(voltage_objs):
            if obj is not None:
                cg.add(parent.set_reference_voltage(i, obj))

    if current_cfg := config.get(CONF_REFERENCE_CURRENT):
        for i, key in enumerate(PHASES):
            if validated := current_cfg.get(key):
                obj = await number.new_number(
                    validated,
                    min_value=validated["min_value"],
                    max_value=validated["max_value"],
                    step=validated["step"],
                )
                await cg.register_parented(obj, parent)
                cg.add(parent.set_reference_current(i, obj))

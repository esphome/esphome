import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_MOVE_THRESHOLD,
    CONF_STILL_THRESHOLD,
    CONF_TIMEOUT,
    ENTITY_CATEGORY_CONFIG,
    ICON_LIGHTBULB,
    ICON_MOTION_SENSOR,
    ICON_TIMELAPSE,
    UNIT_PERCENT,
    UNIT_SECOND,
)
from esphome.types import ConfigType

from . import CONF_LD2412_ID, LD2412Component

CONF_LIGHT_THRESHOLD = "light_threshold"
CONF_MAX_DISTANCE_GATE = "max_distance_gate"
CONF_MIN_DISTANCE_GATE = "min_distance_gate"

TIMEOUT_GROUP = "timeout"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ID): cv.declare_id(cg.EntityBase),
        cv.GenerateID(CONF_LD2412_ID): cv.use_id(LD2412Component),
        cv.Optional(CONF_LIGHT_THRESHOLD): number.number_schema(
            number.ApplyNumber,
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon=ICON_LIGHTBULB,
        ),
        cv.Optional(CONF_MAX_DISTANCE_GATE): number.number_schema(
            number.ApplyNumber,
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon=ICON_MOTION_SENSOR,
        ),
        cv.Optional(CONF_MIN_DISTANCE_GATE): number.number_schema(
            number.ApplyNumber,
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon=ICON_MOTION_SENSOR,
        ),
        cv.Optional(CONF_TIMEOUT): number.number_schema(
            number.ApplyNumber,
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon=ICON_TIMELAPSE,
            unit_of_measurement=UNIT_SECOND,
        ),
    }
)

CONFIG_SCHEMA = CONFIG_SCHEMA.extend(
    cv.indexed_keys(
        "gate_{}",
        14,
        {
            cv.Required(CONF_MOVE_THRESHOLD): number.number_schema(
                number.ApplyNumber,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon=ICON_MOTION_SENSOR,
                unit_of_measurement=UNIT_PERCENT,
            ),
            cv.Required(CONF_STILL_THRESHOLD): number.number_schema(
                number.ApplyNumber,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon=ICON_MOTION_SENSOR,
                unit_of_measurement=UNIT_PERCENT,
            ),
        },
        start=0,
    )
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_LD2412_ID])
    numbers = number.sub_numbers(config, parent=hub, hub=hub)
    await numbers(
        CONF_LIGHT_THRESHOLD,
        hub.set_light_threshold_number,
        min_value=0,
        max_value=255,
        step=1,
        apply="set_light_out_control()",
        publish="before",
    )
    basic = {"apply": "set_basic_config()", "publish": "before"}
    await numbers(
        CONF_MAX_DISTANCE_GATE,
        hub.set_max_distance_gate_number,
        min_value=2,
        max_value=13,
        step=1,
        **basic,
    )
    await numbers(
        CONF_MIN_DISTANCE_GATE,
        hub.set_min_distance_gate_number,
        min_value=1,
        max_value=12,
        step=1,
        **basic,
    )
    threshold = {
        "min_value": 0,
        "max_value": 100,
        "step": 1,
        "apply": "set_gate_threshold(entity)",
        "publish": "before",
    }
    await numbers.indexed(
        cv.numbered_keys("gate_{}", 14, start=0),
        CONF_MOVE_THRESHOLD,
        CONF_STILL_THRESHOLD,
        prefix="gate",
        **threshold,
    )
    await numbers(
        CONF_TIMEOUT,
        hub.set_timeout_number,
        min_value=0,
        max_value=900,
        step=1,
        **basic,
    )

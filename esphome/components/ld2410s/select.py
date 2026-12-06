from esphome import preferences
import esphome.codegen as cg
from esphome.components import select
from esphome.components.const import CONF_OUTPUT_MODE
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG, ICON_PULSE
from esphome.types import ConfigType

from . import CONF_LD2410S_ID, STANDARD_OUTPUT_DEFINE, LD2410SComponent

DEPENDENCIES = ["ld2410s"]

CONF_RESPONSE_SPEED = "response_speed"

CONFIG_SCHEMA = {
    cv.GenerateID(CONF_LD2410S_ID): cv.use_id(LD2410SComponent),
    cv.Optional(CONF_RESPONSE_SPEED): select.select_schema(
        select.ApplySelect,
        entity_category=ENTITY_CATEGORY_CONFIG,
        icon="mdi:speedometer",
    ),
    # Minimal frames are the module's default; standard ones add the energy of every gate, engineering ones also the
    # module's timers
    cv.Optional(CONF_OUTPUT_MODE): select.select_schema(
        select.ApplySelect,
        entity_category=ENTITY_CATEGORY_CONFIG,
        icon=ICON_PULSE,
    ),
}


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_LD2410S_ID])
    if CONF_RESPONSE_SPEED in config:
        cg.add_define("USE_LD2410S_PARAMETERS")
    if CONF_OUTPUT_MODE in config:
        cg.add_define(STANDARD_OUTPUT_DEFINE)
        preferences.reserve_preferences(1, 1)  # the output mode is kept on this device
    selects = select.sub_selects(config, parent=hub)
    await selects(
        CONF_RESPONSE_SPEED,
        hub.set_response_speed_select,
        options=["Normal", "Fast"],
        apply="control_response_speed(entity, index)",
    )
    await selects(
        CONF_OUTPUT_MODE,
        hub.set_output_mode_select,
        options=["Minimal", "Standard", "Engineering"],
        apply="control_output_mode(entity, index)",
    )

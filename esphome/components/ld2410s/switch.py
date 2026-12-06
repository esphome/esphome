import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_SWITCH, ENTITY_CATEGORY_CONFIG, ICON_PULSE
from esphome.types import ConfigType

from . import CONF_LD2410S_ID, STANDARD_OUTPUT_DEFINE, LD2410SComponent

DEPENDENCIES = ["ld2410s"]

CONF_STANDARD_OUTPUT = "standard_output"

CONFIG_SCHEMA = {
    cv.GenerateID(CONF_LD2410S_ID): cv.use_id(LD2410SComponent),
    # On: standard frames with the energy of every gate; off: minimal frames (the module's default)
    cv.Optional(CONF_STANDARD_OUTPUT): switch.switch_schema(
        switch.ApplySwitch,
        device_class=DEVICE_CLASS_SWITCH,
        entity_category=ENTITY_CATEGORY_CONFIG,
        icon=ICON_PULSE,
        default_restore_mode="RESTORE_DEFAULT_OFF",
    ),
}


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_LD2410S_ID])
    if CONF_STANDARD_OUTPUT in config:
        cg.add_define(STANDARD_OUTPUT_DEFINE)
    switches = switch.sub_switches(config, parent=hub)
    await switches(
        CONF_STANDARD_OUTPUT,
        hub.set_standard_output_switch,
        apply="set_standard_output(state)",
        publish="before",
    )

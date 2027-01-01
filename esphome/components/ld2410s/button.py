import esphome.codegen as cg
from esphome.components import button
import esphome.config_validation as cv
from esphome.const import CONF_FACTORY_RESET
from esphome.types import ConfigType

from . import CONF_LD2410S_ID, LD2410SComponent

DEPENDENCIES = ["ld2410s"]

CONFIG_SCHEMA = {
    cv.GenerateID(CONF_LD2410S_ID): cv.use_id(LD2410SComponent),
    cv.Optional(CONF_FACTORY_RESET): button.factory_reset_button_schema(
        button.ApplyButton
    ),
}


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_LD2410S_ID])
    buttons = button.sub_buttons(config, parent=hub)
    if CONF_FACTORY_RESET in config:
        # The reset needs the firmware check and reads the parameters back
        cg.add_define("USE_LD2410S_FACTORY_RESET")
        cg.add_define("USE_LD2410S_PARAMETERS")
    await buttons(CONF_FACTORY_RESET, None, apply="factory_reset()")

from esphome.components import button
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG
from esphome.types import ConfigType

from . import CONF_HOMEMATICIP_DEVICE_ID, DEVICE_SCHEMA, final_validate_kind

DEPENDENCIES = ["homematicip"]

CONF_CALIBRATE = "calibrate"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_CALIBRATE): button.button_schema(
            button.ApplyButton, entity_category=ENTITY_CATEGORY_CONFIG
        ),
    }
).extend(DEVICE_SCHEMA)
FINAL_VALIDATE_SCHEMA = final_validate_kind("shutter")


async def to_code(config: ConfigType) -> None:
    buttons = button.sub_buttons(config, parent=config[CONF_HOMEMATICIP_DEVICE_ID])
    await buttons(CONF_CALIBRATE, None, apply="calibrate()")

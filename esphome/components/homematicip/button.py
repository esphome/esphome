from esphome.components import button, cover
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_HOMEMATICIP_DEVICE_ID, DEVICE_SCHEMA, DOMAIN

DEPENDENCIES = ["homematicip"]

CONF_CALIBRATE = "calibrate"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_CALIBRATE): button.button_schema(
            button.ApplyButton, entity_category=ENTITY_CATEGORY_CONFIG
        ),
    }
).extend(DEVICE_SCHEMA)


def _final_validate(config: ConfigType) -> None:
    # Only the cover notices when the shutter ignores the calibration
    device = {CONF_HOMEMATICIP_DEVICE_ID: config[CONF_HOMEMATICIP_DEVICE_ID]}
    if not fv.platform_entries(domain=cover.DOMAIN, platform=DOMAIN, match=device):
        raise cv.Invalid(
            "The calibration needs a cover for the same device",
            path=[CONF_HOMEMATICIP_DEVICE_ID],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    buttons = button.sub_buttons(config, parent=config[CONF_HOMEMATICIP_DEVICE_ID])
    await buttons(CONF_CALIBRATE, None, apply="calibrate()")

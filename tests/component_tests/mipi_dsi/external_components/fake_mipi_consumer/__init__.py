"""A consumer that requests only its selected display's transform API."""

from esphome.components import display, mipi_dsi
import esphome.config_validation as cv
from esphome.const import CONF_DISPLAY_ID
from esphome.types import ConfigType

DEPENDENCIES = ["display"]
DOMAIN = "fake_mipi_consumer"

CONFIG_SCHEMA = cv.Schema({cv.Required(CONF_DISPLAY_ID): cv.use_id(display.Display)})


def _final_validate(config: ConfigType) -> ConfigType:
    if config[CONF_DISPLAY_ID] not in mipi_dsi.get_data().rgb565_transform_ids:
        raise cv.Invalid("A little-endian RGB565 MIPI display is required")
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    await mipi_dsi.request_rgb565_transform(config[CONF_DISPLAY_ID])

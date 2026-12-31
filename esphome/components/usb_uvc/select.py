"""Filter of a USB webcam against flicker of lamps."""

import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import CONF_ID, ENTITY_CATEGORY_CONFIG
from esphome.types import ConfigType

from . import CONF_USB_UVC_ID, UVCCamera, get_controls_hub

CONF_POWER_LINE_FREQUENCY = "power_line_frequency"
# In the order of the values in the USB Video Class specification
POWER_LINE_FREQUENCIES = ["Off", "50 Hz", "60 Hz", "Automatic"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ID): cv.declare_id(cg.EntityBase),
        cv.GenerateID(CONF_USB_UVC_ID): cv.use_id(UVCCamera),
        cv.Optional(CONF_POWER_LINE_FREQUENCY): select.select_schema(
            select.ApplySelect,
            icon="mdi:sine-wave",
            entity_category=ENTITY_CATEGORY_CONFIG,
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await get_controls_hub(config)
    selects = select.sub_selects(config, parent=hub)
    await selects(
        CONF_POWER_LINE_FREQUENCY,
        options=POWER_LINE_FREQUENCIES,
        apply="set_control(usb_uvc::CONTROL_POWER_LINE_FREQUENCY, index)",
    )

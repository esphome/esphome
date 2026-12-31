"""Automatic modes of a USB webcam."""

import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_ID, ENTITY_CATEGORY_CONFIG
from esphome.types import ConfigType

from . import CONF_USB_UVC_ID, UVCCamera, get_controls_hub

CONF_AUTO_EXPOSURE = "auto_exposure"
CONF_AUTO_FOCUS = "auto_focus"
CONF_AUTO_WHITE_BALANCE = "auto_white_balance"

CONTROLS = {
    CONF_AUTO_WHITE_BALANCE: "mdi:white-balance-auto",
    CONF_AUTO_EXPOSURE: "mdi:brightness-auto",
    CONF_AUTO_FOCUS: "mdi:focus-auto",
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ID): cv.declare_id(cg.EntityBase),
        cv.GenerateID(CONF_USB_UVC_ID): cv.use_id(UVCCamera),
        **{
            # The camera starts in its own mode, which is published once it is connected
            cv.Optional(key): switch.switch_schema(
                switch.ApplySwitch,
                icon=icon,
                entity_category=ENTITY_CATEGORY_CONFIG,
                default_restore_mode="DISABLED",
            )
            for key, icon in CONTROLS.items()
        },
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await get_controls_hub(config)
    switches = switch.sub_switches(config, parent=hub)
    for key in CONTROLS:
        name = cg.RawExpression(f"usb_uvc::CONTROL_{key.upper()}")
        await switches(
            key,
            lambda entity, name=name: hub.set_control_switch(name, entity),
            apply=f"set_control({name}, state)",
        )

"""Automatic modes of a USB webcam."""

import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_INFRARED
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import (
    CONF_USB_UVC_ID,
    apply_control,
    control,
    entities_schema,
    get_controls_hub,
    one_platform_per_camera,
)

CONF_AUTO_EXPOSURE = "auto_exposure"
CONF_AUTO_FOCUS = "auto_focus"
CONF_AUTO_WHITE_BALANCE = "auto_white_balance"

CONTROLS = {
    CONF_AUTO_WHITE_BALANCE: "mdi:white-balance-auto",
    CONF_AUTO_EXPOSURE: "mdi:brightness-auto",
    CONF_AUTO_FOCUS: "mdi:focus-auto",
}

# The camera starts in its own mode, which is published once it is connected
CONFIG_SCHEMA = entities_schema(
    switch.switch_schema,
    switch.ApplySwitch,
    {key: {"icon": icon} for key, icon in CONTROLS.items()},
    default_restore_mode="DISABLED",
).extend(
    {
        cv.Optional(CONF_INFRARED): switch.switch_schema(
            switch.ApplySwitch,
            icon="mdi:face-recognition",
        ),
    }
)


def _validate_infrared(config: ConfigType) -> ConfigType:
    hub = fv.get_declaring_config(config[CONF_USB_UVC_ID])
    if CONF_INFRARED in config and CONF_INFRARED not in hub:
        raise cv.Invalid(
            f"Add '{CONF_INFRARED}' to usb_uvc to use this switch", path=[CONF_INFRARED]
        )
    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    one_platform_per_camera(switch.DOMAIN), _validate_infrared
)


async def to_code(config: ConfigType) -> None:
    if any(key in config for key in CONTROLS):
        await get_controls_hub(config)
    hub = await cg.get_variable(config[CONF_USB_UVC_ID])
    switches = switch.sub_switches(config, parent=hub)
    await switches(CONF_INFRARED, apply="set_infrared(state)", publish="before")
    for key in CONTROLS:
        await switches(
            key,
            lambda entity, key=key: hub.set_control_switch(control(key), entity),
            apply=apply_control(key, MockObj("state")),
        )

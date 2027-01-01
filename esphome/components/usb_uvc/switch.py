"""Automatic modes of a USB webcam."""

from esphome.components import switch
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType

from . import (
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
)
FINAL_VALIDATE_SCHEMA = one_platform_per_camera(switch.DOMAIN)


async def to_code(config: ConfigType) -> None:
    hub = await get_controls_hub(config)
    switches = switch.sub_switches(config, parent=hub)
    for key in CONTROLS:
        await switches(
            key,
            lambda entity, key=key: hub.set_control_switch(control(key), entity),
            apply=apply_control(key, MockObj("state")),
        )

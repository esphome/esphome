"""Picture controls of a USB webcam that have a range."""

from typing import NamedTuple

import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv
from esphome.const import (
    CONF_BRIGHTNESS,
    CONF_CONTRAST,
    CONF_GAIN,
    CONF_ID,
    ENTITY_CATEGORY_CONFIG,
    UNIT_KELVIN,
    UNIT_MILLISECOND,
    UNIT_PERCENT,
)
from esphome.types import ConfigType

from . import CONF_USB_UVC_ID, UVCCamera, get_controls_hub

CONF_BACKLIGHT_COMPENSATION = "backlight_compensation"
CONF_EXPOSURE_TIME = "exposure_time"
CONF_FOCUS = "focus"
CONF_GAMMA = "gamma"
CONF_HUE = "hue"
CONF_SATURATION = "saturation"
CONF_SHARPNESS = "sharpness"
CONF_WHITE_BALANCE_TEMPERATURE = "white_balance_temperature"
CONF_ZOOM = "zoom"


class Range(NamedTuple):
    unit: str
    icon: str
    min_value: float = 0
    max_value: float = 100
    step: float = 1


# A percentage is of the range that the camera reports, which is only known once it is connected
CONTROLS = {
    CONF_BRIGHTNESS: Range(UNIT_PERCENT, "mdi:brightness-6"),
    CONF_CONTRAST: Range(UNIT_PERCENT, "mdi:contrast-box"),
    CONF_SATURATION: Range(UNIT_PERCENT, "mdi:palette"),
    CONF_HUE: Range(UNIT_PERCENT, "mdi:palette-outline"),
    CONF_SHARPNESS: Range(UNIT_PERCENT, "mdi:image-filter-center-focus"),
    CONF_GAMMA: Range(UNIT_PERCENT, "mdi:gamma"),
    CONF_GAIN: Range(UNIT_PERCENT, "mdi:signal"),
    CONF_BACKLIGHT_COMPENSATION: Range(UNIT_PERCENT, "mdi:weather-sunset"),
    CONF_FOCUS: Range(UNIT_PERCENT, "mdi:image-filter-center-focus"),
    CONF_ZOOM: Range(UNIT_PERCENT, "mdi:magnify"),
    CONF_WHITE_BALANCE_TEMPERATURE: Range(
        UNIT_KELVIN, "mdi:thermometer", 2000, 10000, 10
    ),
    CONF_EXPOSURE_TIME: Range(UNIT_MILLISECOND, "mdi:camera-timer", 0.1, 1000, 0.1),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ID): cv.declare_id(cg.EntityBase),
        cv.GenerateID(CONF_USB_UVC_ID): cv.use_id(UVCCamera),
        **{
            cv.Optional(key): number.number_schema(
                number.ApplyNumber,
                unit_of_measurement=control.unit,
                icon=control.icon,
                entity_category=ENTITY_CATEGORY_CONFIG,
            )
            for key, control in CONTROLS.items()
        },
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await get_controls_hub(config)
    numbers = number.sub_numbers(config, parent=hub)
    for key, control in CONTROLS.items():
        name = cg.RawExpression(f"usb_uvc::CONTROL_{key.upper()}")
        await numbers(
            key,
            lambda entity, name=name: hub.set_control_number(name, entity),
            min_value=control.min_value,
            max_value=control.max_value,
            step=control.step,
            apply=f"set_control({name}, value)",
        )

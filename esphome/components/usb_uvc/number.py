"""Picture controls of a USB webcam that have a range."""

from typing import NamedTuple

from esphome.components import number
from esphome.const import (
    CONF_BRIGHTNESS,
    CONF_CONTRAST,
    CONF_GAIN,
    UNIT_KELVIN,
    UNIT_MILLISECOND,
    UNIT_PERCENT,
)
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType

from . import (
    apply_control,
    control,
    entities_schema,
    get_controls_hub,
    one_platform_per_camera,
)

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
    icon: str
    unit: str = UNIT_PERCENT
    min_value: float = 0
    max_value: float = 100
    step: float = 1


# A percentage is of the range that the camera reports, which is only known once it is connected
CONTROLS = {
    CONF_BRIGHTNESS: Range("mdi:brightness-6"),
    CONF_CONTRAST: Range("mdi:contrast-box"),
    CONF_SATURATION: Range("mdi:palette"),
    CONF_HUE: Range("mdi:palette-outline"),
    CONF_SHARPNESS: Range("mdi:image-filter-center-focus"),
    CONF_GAMMA: Range("mdi:gamma"),
    CONF_GAIN: Range("mdi:signal"),
    CONF_BACKLIGHT_COMPENSATION: Range("mdi:weather-sunset"),
    CONF_FOCUS: Range("mdi:image-filter-center-focus"),
    CONF_ZOOM: Range("mdi:magnify"),
    CONF_WHITE_BALANCE_TEMPERATURE: Range(
        "mdi:thermometer", UNIT_KELVIN, 2000, 10000, 10
    ),
    CONF_EXPOSURE_TIME: Range("mdi:camera-timer", UNIT_MILLISECOND, 0.1, 1000, 0.1),
}

CONFIG_SCHEMA = entities_schema(
    number.number_schema,
    number.ApplyNumber,
    {
        key: {"icon": range_.icon, "unit_of_measurement": range_.unit}
        for key, range_ in CONTROLS.items()
    },
)
FINAL_VALIDATE_SCHEMA = one_platform_per_camera(number.DOMAIN)


async def to_code(config: ConfigType) -> None:
    hub = await get_controls_hub(config)
    numbers = number.sub_numbers(config, parent=hub)
    for key, range_ in CONTROLS.items():
        await numbers(
            key,
            lambda entity, key=key: hub.set_control_number(control(key), entity),
            min_value=range_.min_value,
            max_value=range_.max_value,
            step=range_.step,
            apply=apply_control(key, MockObj("value")),
        )

from collections.abc import Callable
import re

from esphome import automation
import esphome.codegen as cg
from esphome.components import select
from esphome.const import CONF_RESOLUTION
from esphome.cpp_generator import MockObj, StaticCastExpression
from esphome.types import ConfigType

from .. import (
    CONF_AEC_MODE,
    CONF_AGC_GAIN_CEILING,
    CONF_AGC_MODE,
    CONF_SPECIAL_EFFECT,
    CONF_WB_MODE,
    ENUM_GAIN_CEILING,
    ENUM_GAIN_CONTROL_MODE,
    ENUM_SPECIAL_EFFECT,
    ENUM_WB_MODE,
    FRAME_SIZES,
    INITIAL_STATE_PUBLISHER,
    ESP32AgcGainCeiling,
    ESP32CameraFrameSize,
    ESP32GainControlMode,
    ESP32SpecialEffect,
    ESP32WhiteBalanceMode,
    apply_setting,
    entities_schema,
    get_camera,
    one_platform_per_camera,
)

DEPENDENCIES = ["esp32_camera"]


def _title(key: str) -> str:
    return key.replace("_", " ").title()


# key: (icon, camera option table, option label, C++ enum); each key is also the camera setting, set with
# set_<key>(). The tables are in the order of the C++ enum values, so the option index is the value.
ENTITIES: dict[str, tuple[str, dict, Callable[[str], str], cg.MockObj]] = {
    CONF_SPECIAL_EFFECT: (
        "mdi:filter",
        ENUM_SPECIAL_EFFECT,
        _title,
        ESP32SpecialEffect,
    ),
    CONF_WB_MODE: (
        "mdi:white-balance-auto",
        ENUM_WB_MODE,
        _title,
        ESP32WhiteBalanceMode,
    ),
    CONF_AEC_MODE: (
        "mdi:auto-fix",
        ENUM_GAIN_CONTROL_MODE,
        _title,
        ESP32GainControlMode,
    ),
    CONF_AGC_MODE: (
        "mdi:auto-fix",
        ENUM_GAIN_CONTROL_MODE,
        _title,
        ESP32GainControlMode,
    ),
    CONF_AGC_GAIN_CEILING: (
        "mdi:signal",
        ENUM_GAIN_CEILING,
        str.lower,
        ESP32AgcGainCeiling,
    ),
}
# The WIDTHxHEIGHT names in the driver's framesize_t order, so the option index is the size; the others
# are aliases
RESOLUTION_OPTIONS = [
    size.lower() for size in FRAME_SIZES if re.fullmatch(r"\d+X\d+", size)
]

CONFIG_SCHEMA = entities_schema(
    select.select_schema,
    select.ApplySelect,
    {key: icon for key, (icon, *_) in ENTITIES.items()}
    | {CONF_RESOLUTION: "mdi:image-size-select-large"},
)
# The camera keeps one pointer to the resolution select
FINAL_VALIDATE_SCHEMA = one_platform_per_camera(select.DOMAIN)


async def to_code(config: ConfigType) -> None:
    hub, camera = await get_camera(config)
    index = MockObj("index")
    selects = select.sub_selects(config, parent=hub)
    for key, (_, table, label, enum) in ENTITIES.items():
        var = await selects(
            key,
            None,
            options=[label(option) for option in table],
            apply=apply_setting(f"set_{key}", StaticCastExpression(enum, index)),
            publish="after",
        )
        if var is None:
            continue
        # A size_t picks the index overload; a bare 0 could also be a null option name
        initial = StaticCastExpression(cg.size_t, list(table).index(camera[key]))
        INITIAL_STATE_PUBLISHER.add(
            hub, automation.parent_ref(var).publish_state(initial)
        )
    if CONF_RESOLUTION in config:
        cg.add_define("USE_ESP32_CAMERA_RESOLUTION_SELECT")
        # The camera publishes the size the driver runs at after each start, which can be a smaller one
        await selects(
            CONF_RESOLUTION,
            options=RESOLUTION_OPTIONS,
            apply=apply_setting(
                "set_frame_size", StaticCastExpression(ESP32CameraFrameSize, index)
            ),
        )

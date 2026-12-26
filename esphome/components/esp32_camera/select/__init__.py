from collections.abc import Callable
import re

from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import CONF_RESOLUTION, ENTITY_CATEGORY_CONFIG
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import (
    CONF_AEC_MODE,
    CONF_AGC_GAIN_CEILING,
    CONF_AGC_MODE,
    CONF_ESP32_CAMERA_ID,
    CONF_SPECIAL_EFFECT,
    CONF_WB_MODE,
    ENUM_GAIN_CEILING,
    ENUM_GAIN_CONTROL_MODE,
    ENUM_SPECIAL_EFFECT,
    ENUM_WB_MODE,
    FRAME_SIZES,
    INITIAL_STATE_PUBLISHER,
    ESP32AgcGainCeiling,
    ESP32Camera,
    ESP32CameraFrameSize,
    ESP32GainControlMode,
    ESP32SpecialEffect,
    ESP32WhiteBalanceMode,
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
RESOLUTION_ICON = "mdi:image-size-select-large"
# The WIDTHxHEIGHT names, one per ESP32CameraFrameSize in its order; the others are aliases
RESOLUTION_OPTIONS = [
    size.lower() for size in FRAME_SIZES if re.fullmatch(r"\d+X\d+", size)
]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ESP32_CAMERA_ID): cv.use_id(ESP32Camera),
        **{
            cv.Optional(key): select.select_schema(
                select.ApplySelect,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon=icon,
            )
            for key, icon in (
                *((key, icon) for key, (icon, *_) in ENTITIES.items()),
                (CONF_RESOLUTION, RESOLUTION_ICON),
            )
        },
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_ESP32_CAMERA_ID])
    camera = fv.get_declaring_config(config[CONF_ESP32_CAMERA_ID], CORE.config)
    selects = select.sub_selects(config, parent=hub)
    for key, (_, table, label, enum) in ENTITIES.items():
        var = await selects(
            key,
            None,
            options=[label(option) for option in table],
            apply=f"apply_setting(&{ESP32Camera}::set_{key}, static_cast<{enum}>(index))",
            publish="after",
        )
        if var is not None:
            # size_t{} picks the index overload; a bare 0 could also be a null option name
            index = cg.RawExpression(f"size_t{{{list(table).index(camera[key])}}}")
            INITIAL_STATE_PUBLISHER.add(hub, parent_ref(var).publish_state(index))
    if CONF_RESOLUTION in config:
        cg.add_define("USE_ESP32_CAMERA_RESOLUTION_SELECT")
        # The camera publishes the size the driver runs at after each start, which can be a smaller one
        await selects(
            CONF_RESOLUTION,
            options=RESOLUTION_OPTIONS,
            apply=(
                f"apply_setting(&{ESP32Camera}::set_frame_size, "
                f"static_cast<{ESP32CameraFrameSize}>(index))"
            ),
        )

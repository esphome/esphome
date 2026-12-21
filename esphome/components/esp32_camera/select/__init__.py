import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import CONF_RESOLUTION, ENTITY_CATEGORY_CONFIG

from .. import (
    CONF_AEC_MODE,
    CONF_AGC_GAIN_CEILING,
    CONF_AGC_MODE,
    CONF_ESP32_CAMERA_ID,
    CONF_SPECIAL_EFFECT,
    CONF_WB_MODE,
    ESP32Camera,
    esp32_camera_ns,
)

DEPENDENCIES = ["esp32_camera"]

ESP32CameraSelect = esp32_camera_ns.class_(
    "ESP32CameraSelect", select.Select, cg.Component, cg.Parented.template(ESP32Camera)
)
ESP32CameraSelectType = esp32_camera_ns.enum("ESP32CameraSelectType", is_class=True)

# The options are in the order of the C++ enum values
ENTITIES = {
    CONF_SPECIAL_EFFECT: (
        "SPECIAL_EFFECT",
        "mdi:filter",
        [
            "None",
            "Negative",
            "Grayscale",
            "Red Tint",
            "Green Tint",
            "Blue Tint",
            "Sepia",
        ],
    ),
    CONF_WB_MODE: (
        "WB_MODE",
        "mdi:white-balance-auto",
        ["Auto", "Sunny", "Cloudy", "Office", "Home"],
    ),
    CONF_AEC_MODE: ("AEC_MODE", "mdi:auto-fix", ["Manual", "Auto"]),
    CONF_AGC_MODE: ("AGC_MODE", "mdi:auto-fix", ["Manual", "Auto"]),
    CONF_AGC_GAIN_CEILING: (
        "AGC_GAIN_CEILING",
        "mdi:signal",
        ["2x", "4x", "8x", "16x", "32x", "64x", "128x"],
    ),
    CONF_RESOLUTION: (
        "RESOLUTION",
        "mdi:image-size-select-large",
        [
            "160x120",
            "176x144",
            "240x176",
            "320x240",
            "400x296",
            "640x480",
            "800x600",
            "1024x768",
            "1280x1024",
            "1600x1200",
            "1920x1080",
            "720x1280",
            "864x1536",
            "2048x1536",
            "2560x1440",
            "2560x1600",
            "1080x1920",
            "2560x1920",
            "1280x720",
            "2592x1944",
        ],
    ),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ESP32_CAMERA_ID): cv.use_id(ESP32Camera),
        **{
            cv.Optional(key): select.select_schema(
                ESP32CameraSelect,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon=icon,
            ).extend(cv.COMPONENT_SCHEMA)
            for key, (_, icon, _) in ENTITIES.items()
        },
    }
)


async def to_code(config):
    cg.add_define("USE_ESP32_CAMERA_SELECT")
    for key, (kind, _, options) in ENTITIES.items():
        if (conf := config.get(key)) is None:
            continue
        var = await select.new_select(conf, options=options, fixed_options=True)
        await cg.register_component(var, conf)
        await cg.register_parented(var, config[CONF_ESP32_CAMERA_ID])
        cg.add(var.set_type(getattr(ESP32CameraSelectType, kind)))

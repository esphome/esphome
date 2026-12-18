import esphome.codegen as cg
from esphome.components import number
from esphome.components.const import CONF_JPEG_QUALITY, CONF_PIXEL_FORMAT
import esphome.config_validation as cv
from esphome.const import CONF_BRIGHTNESS, CONF_CONTRAST, ENTITY_CATEGORY_CONFIG
import esphome.final_validate as fv

from .. import (
    CONF_AE_LEVEL,
    CONF_AEC_VALUE,
    CONF_AGC_VALUE,
    CONF_ESP32_CAMERA_ID,
    CONF_SATURATION,
    DOMAIN,
    ESP32Camera,
    esp32_camera_ns,
)

DEPENDENCIES = ["esp32_camera"]

ESP32CameraNumber = esp32_camera_ns.class_(
    "ESP32CameraNumber", number.Number, cg.Component, cg.Parented.template(ESP32Camera)
)
ESP32CameraNumberType = esp32_camera_ns.enum("ESP32CameraNumberType", is_class=True)

# key: (type, icon, minimum, maximum, step)
ENTITIES = {
    CONF_CONTRAST: ("CONTRAST", "mdi:contrast-box", -2, 2, 1),
    CONF_BRIGHTNESS: ("BRIGHTNESS", "mdi:brightness-6", -2, 2, 1),
    CONF_SATURATION: ("SATURATION", "mdi:palette-outline", -2, 2, 1),
    CONF_AE_LEVEL: ("AE_LEVEL", "mdi:brightness-auto", -2, 2, 1),
    CONF_AEC_VALUE: ("AEC_VALUE", "mdi:camera-iris", 0, 1200, 1),
    CONF_AGC_VALUE: ("AGC_VALUE", "mdi:signal", 0, 30, 1),
    CONF_JPEG_QUALITY: ("JPEG_QUALITY", "mdi:image-filter-hdr", 6, 63, 1),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ESP32_CAMERA_ID): cv.use_id(ESP32Camera),
        **{
            cv.Optional(key): number.number_schema(
                ESP32CameraNumber,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon=icon,
            ).extend(cv.COMPONENT_SCHEMA)
            for key, (_, icon, *_) in ENTITIES.items()
        },
    }
)


def _final_validate(config):
    if CONF_JPEG_QUALITY not in config:
        return
    camera = fv.full_config.get()[DOMAIN]
    # A converted format with jpeg_quality 0 is built without the JPEG encoder
    if camera[CONF_PIXEL_FORMAT] != "JPEG" and camera[CONF_JPEG_QUALITY] == 0:
        raise cv.Invalid(
            f"'{CONF_JPEG_QUALITY}' has no effect on a pixel format that is not converted to JPEG, "
            f"set '{CONF_JPEG_QUALITY}' on '{DOMAIN}'",
            path=[CONF_JPEG_QUALITY],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    for key, (kind, _, minimum, maximum, step) in ENTITIES.items():
        if (conf := config.get(key)) is None:
            continue
        var = await number.new_number(
            conf, min_value=minimum, max_value=maximum, step=step
        )
        await cg.register_component(var, conf)
        await cg.register_parented(var, config[CONF_ESP32_CAMERA_ID])
        cg.add(var.set_type(getattr(ESP32CameraNumberType, kind)))

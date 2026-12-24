from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import number
from esphome.components.const import CONF_JPEG_QUALITY, CONF_PIXEL_FORMAT
import esphome.config_validation as cv
from esphome.const import CONF_BRIGHTNESS, CONF_CONTRAST, ENTITY_CATEGORY_CONFIG
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import (
    AEC_VALUE_RANGE,
    AGC_VALUE_RANGE,
    CAMERA_PARAM_RANGE,
    CONF_AE_LEVEL,
    CONF_AEC_VALUE,
    CONF_AGC_VALUE,
    CONF_ESP32_CAMERA_ID,
    CONF_SATURATION,
    DOMAIN,
    INITIAL_STATE_PUBLISHER,
    JPEG_QUALITY_RANGE,
    ESP32Camera,
    converts_to_jpeg,
)

DEPENDENCIES = ["esp32_camera"]

# key: (icon, (minimum, maximum)); each key is also the camera setting, set with set_<key>()
ENTITIES = {
    CONF_CONTRAST: ("mdi:contrast-box", CAMERA_PARAM_RANGE),
    CONF_BRIGHTNESS: ("mdi:brightness-6", CAMERA_PARAM_RANGE),
    CONF_SATURATION: ("mdi:palette-outline", CAMERA_PARAM_RANGE),
    CONF_AE_LEVEL: ("mdi:brightness-auto", CAMERA_PARAM_RANGE),
    CONF_AEC_VALUE: ("mdi:camera-iris", AEC_VALUE_RANGE),
    CONF_AGC_VALUE: ("mdi:signal", AGC_VALUE_RANGE),
    CONF_JPEG_QUALITY: ("mdi:image-filter-hdr", JPEG_QUALITY_RANGE),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ESP32_CAMERA_ID): cv.use_id(ESP32Camera),
        **{
            cv.Optional(key): number.number_schema(
                number.ApplyNumber,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon=icon,
            )
            for key, (icon, _) in ENTITIES.items()
        },
    }
)


def _final_validate(config: ConfigType) -> None:
    if CONF_JPEG_QUALITY not in config:
        return
    camera = fv.get_declaring_config(config[CONF_ESP32_CAMERA_ID])
    if camera[CONF_PIXEL_FORMAT] != "JPEG" and not converts_to_jpeg(camera):
        raise cv.Invalid(
            f"'{CONF_JPEG_QUALITY}' has no effect on a pixel format that is not converted to JPEG, "
            f"set '{CONF_JPEG_QUALITY}' on '{DOMAIN}'",
            path=[CONF_JPEG_QUALITY],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_ESP32_CAMERA_ID])
    camera = fv.get_declaring_config(config[CONF_ESP32_CAMERA_ID], CORE.config)
    numbers = number.sub_numbers(config, parent=hub)
    for key, (_, (minimum, maximum)) in ENTITIES.items():
        var = await numbers(
            key,
            None,
            min_value=minimum,
            max_value=maximum,
            step=1,
            # NumberCall does not enforce the step; round so the published state is what the sensor got
            apply=(
                f"apply_setting(&{ESP32Camera}::set_{key}, "
                "static_cast<int>(value = std::round(value)))"
            ),
            # The camera refuses a JPEG quality it cannot use
            publish="on_success" if key == CONF_JPEG_QUALITY else "after",
        )
        if var is not None:
            INITIAL_STATE_PUBLISHER.add(hub, parent_ref(var).publish_state(camera[key]))

from esphome import automation
import esphome.codegen as cg
from esphome.components import number
from esphome.components.const import CONF_JPEG_QUALITY
import esphome.config_validation as cv
from esphome.const import CONF_BRIGHTNESS, CONF_CONTRAST
from esphome.cpp_generator import BinOpExpression, MockObj, StaticCastExpression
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
    apply_setting,
    entities_schema,
    get_camera,
    one_platform_per_camera,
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

CONFIG_SCHEMA = entities_schema(
    number.number_schema,
    number.ApplyNumber,
    {key: icon for key, (icon, _) in ENTITIES.items()},
)


def _final_validate(config: ConfigType) -> ConfigType:
    if CONF_JPEG_QUALITY not in config:
        return config
    # A JPEG camera always has a quality; 0 is left only for a format that is not converted
    camera = fv.get_declaring_config(config[CONF_ESP32_CAMERA_ID])
    if camera[CONF_JPEG_QUALITY] == 0:
        raise cv.Invalid(
            f"'{CONF_JPEG_QUALITY}' has no effect on a pixel format that is not converted to JPEG, "
            f"set '{CONF_JPEG_QUALITY}' on '{DOMAIN}'",
            path=[CONF_JPEG_QUALITY],
        )
    return config


FINAL_VALIDATE_SCHEMA = cv.All(one_platform_per_camera(number.DOMAIN), _final_validate)


async def to_code(config: ConfigType) -> None:
    hub, camera = await get_camera(config)
    # NumberCall does not enforce the step; round so the published state is what the sensor got
    value = MockObj("value")
    rounded_value = StaticCastExpression(
        cg.int_, BinOpExpression(value, "=", cg.std_ns.round(value))
    )
    numbers = number.sub_numbers(config, parent=hub)
    for key, (_, (minimum, maximum)) in ENTITIES.items():
        var = await numbers(
            key,
            None,
            min_value=minimum,
            max_value=maximum,
            step=1,
            apply=apply_setting(f"set_{key}", rounded_value),
            publish="after",
        )
        if var is None:
            continue
        INITIAL_STATE_PUBLISHER.add(
            hub, automation.parent_ref(var).publish_state(camera[key])
        )

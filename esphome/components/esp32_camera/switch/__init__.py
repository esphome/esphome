import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG

from .. import (
    CONF_AEC2,
    CONF_ESP32_CAMERA_ID,
    CONF_HORIZONTAL_MIRROR,
    CONF_TEST_PATTERN,
    CONF_VERTICAL_FLIP,
    ESP32Camera,
    esp32_camera_ns,
)

DEPENDENCIES = ["esp32_camera"]

ESP32CameraSwitch = esp32_camera_ns.class_(
    "ESP32CameraSwitch", switch.Switch, cg.Component, cg.Parented.template(ESP32Camera)
)
ESP32CameraSwitchType = esp32_camera_ns.enum("ESP32CameraSwitchType", is_class=True)

# key: (type, icon)
ENTITIES = {
    CONF_VERTICAL_FLIP: ("VERTICAL_FLIP", "mdi:swap-vertical"),
    CONF_HORIZONTAL_MIRROR: ("HORIZONTAL_MIRROR", "mdi:reflect-horizontal"),
    CONF_AEC2: ("AEC2", "mdi:auto-fix"),
    CONF_TEST_PATTERN: ("TEST_PATTERN", "mdi:test-tube"),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ESP32_CAMERA_ID): cv.use_id(ESP32Camera),
        **{
            cv.Optional(key): switch.switch_schema(
                ESP32CameraSwitch,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon=icon,
                default_restore_mode="DISABLED",
            ).extend(cv.COMPONENT_SCHEMA)
            for key, (_, icon) in ENTITIES.items()
        },
    }
)


async def to_code(config):
    for key, (kind, _) in ENTITIES.items():
        if (conf := config.get(key)) is None:
            continue
        var = await switch.new_switch(conf)
        await cg.register_component(var, conf)
        await cg.register_parented(var, config[CONF_ESP32_CAMERA_ID])
        cg.add(var.set_type(getattr(ESP32CameraSwitchType, kind)))

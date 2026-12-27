import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_INVERTED, ENTITY_CATEGORY_CONFIG
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import (
    CONF_AEC2,
    CONF_ESP32_CAMERA_ID,
    CONF_HORIZONTAL_MIRROR,
    CONF_TEST_PATTERN,
    CONF_VERTICAL_FLIP,
    ESP32Camera,
    set_initial_state,
)

DEPENDENCIES = ["esp32_camera"]

# Each key is also the camera setting, set with set_<key>()
ICONS = {
    CONF_VERTICAL_FLIP: "mdi:swap-vertical",
    CONF_HORIZONTAL_MIRROR: "mdi:reflect-horizontal",
    CONF_AEC2: "mdi:auto-fix",
    CONF_TEST_PATTERN: "mdi:test-tube",
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ESP32_CAMERA_ID): cv.use_id(ESP32Camera),
        **{
            cv.Optional(key): switch.switch_schema(
                switch.ApplySwitch,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon=icon,
                default_restore_mode="DISABLED",
            )
            for key, icon in ICONS.items()
        },
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_ESP32_CAMERA_ID])
    camera = fv.get_declaring_config(config[CONF_ESP32_CAMERA_ID], CORE.config)
    switches = switch.sub_switches(config, parent=hub)
    for key in ICONS:
        var = await switches(
            key,
            None,
            apply=f"apply_setting(&{ESP32Camera}::set_{key}, state)",
            publish="after",
        )
        if var is None:
            continue
        # Without a restored state, the camera keeps its configured value. A state an on_boot action set
        # first is kept; get_initial_state() still opens the saved state, so a RESTORE_* mode saves changes.
        initial = camera[key] != config[key].get(CONF_INVERTED, False)
        set_initial_state(hub, var, "restore", initial, otherwise="get_initial_state")

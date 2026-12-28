from esphome import automation
from esphome.components import switch
from esphome.const import CONF_INVERTED
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType

from .. import (
    CONF_AEC2,
    CONF_HORIZONTAL_MIRROR,
    CONF_TEST_PATTERN,
    CONF_VERTICAL_FLIP,
    INITIAL_STATE_PUBLISHER,
    apply_setting,
    entities_schema,
    get_camera,
    one_platform_per_camera,
)

DEPENDENCIES = ["esp32_camera"]

# Each key is also the camera setting, set with set_<key>()
ICONS = {
    CONF_VERTICAL_FLIP: "mdi:swap-vertical",
    CONF_HORIZONTAL_MIRROR: "mdi:reflect-horizontal",
    CONF_AEC2: "mdi:auto-fix",
    CONF_TEST_PATTERN: "mdi:test-tube",
}

CONFIG_SCHEMA = entities_schema(
    switch.switch_schema, switch.ApplySwitch, ICONS, default_restore_mode="DISABLED"
)
FINAL_VALIDATE_SCHEMA = one_platform_per_camera(switch.DOMAIN)


async def to_code(config: ConfigType) -> None:
    hub, camera = await get_camera(config)
    switches = switch.sub_switches(config, parent=hub)
    for key in ICONS:
        var = await switches(
            key,
            None,
            apply=apply_setting(f"set_{key}", MockObj("state")),
            publish="after",
        )
        if var is None:
            continue
        # Without a restored state, the camera keeps its configured value
        initial = camera[key] != config[key].get(CONF_INVERTED, False)
        INITIAL_STATE_PUBLISHER.add(hub, automation.parent_ref(var).restore(initial))

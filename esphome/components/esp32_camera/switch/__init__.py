from esphome.components import switch
from esphome.const import CONF_INVERTED
from esphome.types import ConfigType

from .. import (
    CONF_AEC2,
    CONF_HORIZONTAL_MIRROR,
    CONF_TEST_PATTERN,
    CONF_VERTICAL_FLIP,
    ESP32Camera,
    entities_schema,
    get_camera,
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

CONFIG_SCHEMA = entities_schema(
    switch.switch_schema, switch.ApplySwitch, ICONS, default_restore_mode="DISABLED"
)


async def to_code(config: ConfigType) -> None:
    hub, camera = await get_camera(config)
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

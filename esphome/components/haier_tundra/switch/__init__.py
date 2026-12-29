import esphome.codegen as cg
from esphome.components import switch
from esphome.components.const import CONF_RESTORE_ID
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_SWITCH, ENTITY_CATEGORY_CONFIG
from esphome.types import ConfigType

from ..climate import HaierTundra, haier_tundra_ns

CODEOWNERS = ["@fauxpark"]

ICON_LEAF = "mdi:leaf"
ICON_ARROW_DOWN_RIGHT = "mdi:arrow-down-right"
ICON_ARROW_UP_RIGHT_BOLD = "mdi:arrow-up-right-bold"

HaierTundraSwitchRestore = haier_tundra_ns.class_(
    "HaierTundraSwitchRestore", cg.Component
)

CONF_HAIER_TUNDRA_ID = "haier_tundra_id"
CONF_HEALTH_MODE = "health_mode"
CONF_QUIET_MODE = "quiet_mode"
CONF_TURBO_MODE = "turbo_mode"


def _switch_schema(icon: str) -> cv.Schema:
    return switch.switch_schema(
        switch.ApplySwitch,
        icon=icon,
        default_restore_mode="RESTORE_DEFAULT_OFF",
        device_class=DEVICE_CLASS_SWITCH,
        entity_category=ENTITY_CATEGORY_CONFIG,
    )


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_RESTORE_ID): cv.declare_id(HaierTundraSwitchRestore),
        cv.Required(CONF_HAIER_TUNDRA_ID): cv.use_id(HaierTundra),
        cv.Optional(CONF_HEALTH_MODE): _switch_schema(ICON_LEAF),
        cv.Optional(CONF_QUIET_MODE): _switch_schema(ICON_ARROW_DOWN_RIGHT),
        cv.Optional(CONF_TURBO_MODE): _switch_schema(ICON_ARROW_UP_RIGHT_BOLD),
    }
)


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_HAIER_TUNDRA_SWITCH")
    switches = switch.sub_switches(config, parent=config[CONF_HAIER_TUNDRA_ID])
    await switches(CONF_HEALTH_MODE, apply="set_health_mode(state)", publish="after")
    # Quiet and Turbo are refused outside Cool and Heat
    await switches(CONF_QUIET_MODE, apply="set_quiet_mode(state)", publish="on_success")
    await switches(CONF_TURBO_MODE, apply="set_turbo_mode(state)", publish="on_success")
    switch_mask = sum(
        1 << bit
        for bit, key in enumerate((CONF_HEALTH_MODE, CONF_QUIET_MODE, CONF_TURBO_MODE))
        if key in config
    )
    if switch_mask:
        hub = await cg.get_variable(config[CONF_HAIER_TUNDRA_ID])
        restore = cg.new_Pvariable(config[CONF_RESTORE_ID], hub, switch_mask)
        await cg.register_component(restore, {})

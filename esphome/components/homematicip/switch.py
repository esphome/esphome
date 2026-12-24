import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_RESTORE_MODE
from esphome.types import ConfigType

from . import CONF_HOMEMATICIP_DEVICE_ID, LightSwitch

DEPENDENCIES = ["homematicip"]

CONFIG_SCHEMA = switch.switch_schema(
    switch.ApplySwitch, default_restore_mode="DISABLED"
).extend(
    {
        cv.GenerateID(CONF_HOMEMATICIP_DEVICE_ID): cv.use_id(LightSwitch),
        cv.Optional(CONF_RESTORE_MODE): cv.invalid("The device keeps its state itself"),
    }
)


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    # Publishes nothing, as the device confirms the new state
    await switch.sub_switches(config, parent=device).create(
        config, device.set_relay_switch, apply="set_relay(state)"
    )

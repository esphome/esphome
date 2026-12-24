import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_HOMEMATICIP_DEVICE_ID, Device

DEPENDENCIES = ["homematicip"]

CONFIG_SCHEMA = switch.switch_schema(
    switch.ApplySwitch, default_restore_mode="DISABLED"
).extend({cv.GenerateID(CONF_HOMEMATICIP_DEVICE_ID): cv.use_id(Device)})

FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain="switch",
    platform="homematicip",
    keys=(CONF_HOMEMATICIP_DEVICE_ID,),
    message="The device '{}' already has a switch",
)


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    # Publishes nothing, as the device confirms the new state
    await switch.sub_switches(config, parent=device).create(
        config, device.set_relay_switch, apply="set_relay(state)"
    )

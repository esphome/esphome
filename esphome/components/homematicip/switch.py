from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_INITIAL_STATE, CONF_RESTORE_MODE, CONF_RESTORE_STATE
from esphome.types import ConfigType

from . import CONF_HOMEMATICIP_DEVICE_ID, LEVEL_PUBLISHER, Device

DEPENDENCIES = ["homematicip"]

CONFIG_SCHEMA = switch.switch_schema(
    switch.ApplySwitch, default_restore_mode="DISABLED"
).extend(
    {
        cv.GenerateID(CONF_HOMEMATICIP_DEVICE_ID): cv.use_id(Device),
        **cv.indexed_keys(
            (CONF_RESTORE_MODE, CONF_RESTORE_STATE, CONF_INITIAL_STATE),
            cv.invalid("The device keeps its state itself"),
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    # Publishes nothing, as the device confirms the new state
    var = await switch.sub_switches(config, parent=device).create(
        config, None, apply="set_level(state ? 200 : 0)"
    )
    LEVEL_PUBLISHER.add(
        device, parent_ref(var).publish_state(LEVEL_PUBLISHER.param("level") != 0)
    )

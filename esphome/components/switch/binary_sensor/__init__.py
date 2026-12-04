from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_SOURCE_ID
from esphome.types import ConfigType

from .. import Switch, register_state_listener

CODEOWNERS = ["@ssieb"]

CONFIG_SCHEMA = binary_sensor.binary_sensor_schema(binary_sensor.BinarySensor).extend(
    {
        cv.Required(CONF_SOURCE_ID): cv.use_id(Switch),
    }
)


async def to_code(config: ConfigType) -> None:
    var = await binary_sensor.new_binary_sensor(config)
    source = await cg.get_variable(config[CONF_SOURCE_ID])
    # The source's current state, so a change another listener makes during the call is not undone
    register_state_listener(
        source, parent_ref(var).publish_state(parent_ref(source).state)
    )

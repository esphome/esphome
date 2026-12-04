import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import CONF_SOURCE_ID
from esphome.core.entity_helpers import FollowEntity
from esphome.types import ConfigType

from . import Number

_FOLLOW_NUMBER = FollowEntity("add_on_state_callback", ((cg.float_, "x"),), "x")

CONFIG_SCHEMA = sensor.sensor_schema(sensor.Sensor).extend(
    {
        cv.Required(CONF_SOURCE_ID): cv.use_id(Number),
    }
)


async def to_code(config: ConfigType) -> None:
    var = await sensor.new_sensor(config)
    _FOLLOW_NUMBER(var, await cg.get_variable(config[CONF_SOURCE_ID]))

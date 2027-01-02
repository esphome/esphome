"""A sensor with a constant record that is moved to a sub-device on the device."""

import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import RuntimeSensor

CONF_MOVE_TO = "move_to"

CONFIG_SCHEMA = (
    sensor.sensor_schema(RuntimeSensor)
    .extend({cv.Required(CONF_MOVE_TO): cv.sub_device_id})
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    var = await sensor.new_sensor(config)
    await cg.register_component(var, config)
    cg.add(var.set_device(await cg.get_variable(config[CONF_MOVE_TO])))

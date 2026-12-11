import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import CONF_FILE_ID, FileRef, file_ns

FileExistsBinarySensor = file_ns.class_(
    "FileExistsBinarySensor", binary_sensor.BinarySensor, cg.PollingComponent
)

CONFIG_SCHEMA = (
    binary_sensor.binary_sensor_schema(FileExistsBinarySensor)
    .extend({cv.GenerateID(CONF_FILE_ID): cv.use_id(FileRef)})
    .extend(cv.polling_component_schema("10s"))
)


async def to_code(config: ConfigType) -> None:
    file_ref = await cg.get_variable(config[CONF_FILE_ID])
    var = await binary_sensor.new_binary_sensor(config, file_ref)
    await cg.register_component(var, config)

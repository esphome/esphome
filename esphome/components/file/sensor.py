import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_DATA_SIZE, STATE_CLASS_MEASUREMENT, UNIT_BYTES
from esphome.types import ConfigType

from . import CONF_FILE_ID, FileRef, file_ns

FileSizeSensor = file_ns.class_("FileSizeSensor", sensor.Sensor, cg.PollingComponent)

CONFIG_SCHEMA = (
    sensor.sensor_schema(
        FileSizeSensor,
        unit_of_measurement=UNIT_BYTES,
        device_class=DEVICE_CLASS_DATA_SIZE,
        state_class=STATE_CLASS_MEASUREMENT,
        accuracy_decimals=0,
    )
    .extend({cv.GenerateID(CONF_FILE_ID): cv.use_id(FileRef)})
    .extend(cv.polling_component_schema("60s"))
)


async def to_code(config: ConfigType) -> None:
    file_ref = await cg.get_variable(config[CONF_FILE_ID])
    var = await sensor.new_sensor(config, file_ref)
    await cg.register_component(var, config)

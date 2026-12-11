import esphome.codegen as cg
from esphome.components import text_sensor
from esphome.components.const import CONF_SERIAL_NUMBER
import esphome.config_validation as cv
from esphome.const import CONF_STATE
from esphome.types import ConfigType

from . import CONF_SUN_GTIL2_ID, SunGTIL2Component

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_SUN_GTIL2_ID): cv.use_id(SunGTIL2Component),
            cv.Optional(CONF_STATE): text_sensor.text_sensor_schema(
                text_sensor.TextSensor
            ),
            cv.Optional(CONF_SERIAL_NUMBER): text_sensor.text_sensor_schema(
                text_sensor.TextSensor
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_SUN_GTIL2_ID])
    await text_sensor.sub_text_sensors(config, hub=hub).each(
        CONF_STATE, CONF_SERIAL_NUMBER
    )

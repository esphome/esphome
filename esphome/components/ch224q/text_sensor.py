import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import CONF_NAME, CONF_PROTOCOL, ENTITY_CATEGORY_DIAGNOSTIC
from esphome.types import ConfigType

from . import CONF_CH224Q_ID, CH224QComponent

DEPENDENCIES = ["ch224q"]

CONF_CAPABILITIES = "capabilities"

TEXT_SENSOR_SCHEMA = cv.maybe_simple_value(
    text_sensor.text_sensor_schema(entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
    key=CONF_NAME,
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_CH224Q_ID): cv.use_id(CH224QComponent),
        cv.Optional(CONF_PROTOCOL): TEXT_SENSOR_SCHEMA,
        cv.Optional(CONF_CAPABILITIES): TEXT_SENSOR_SCHEMA,
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_CH224Q_ID])
    await text_sensor.sub_text_sensors(config, hub=hub).each(
        CONF_PROTOCOL, CONF_CAPABILITIES
    )

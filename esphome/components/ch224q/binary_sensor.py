import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_NAME, ENTITY_CATEGORY_DIAGNOSTIC
from esphome.types import ConfigType

from . import CONF_CH224Q_ID, CH224QComponent

DEPENDENCIES = ["ch224q"]

CONF_PD_ACTIVE = "pd_active"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_CH224Q_ID): cv.use_id(CH224QComponent),
        cv.Optional(CONF_PD_ACTIVE): cv.maybe_simple_value(
            binary_sensor.binary_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            key=CONF_NAME,
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_CH224Q_ID])
    await binary_sensor.sub_binary_sensors(config)(
        CONF_PD_ACTIVE, hub.set_pd_active_binary_sensor
    )

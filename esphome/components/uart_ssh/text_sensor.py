import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import CONF_ID, ENTITY_CATEGORY_DIAGNOSTIC
from esphome.types import ConfigType

from . import CONF_UART_SSH_ID, UartSsh

DEPENDENCIES = ["uart_ssh"]

CONF_HOST_KEY = "host_key"

CONFIG_SCHEMA = {
    cv.GenerateID(CONF_ID): cv.declare_id(cg.EntityBase),
    cv.GenerateID(CONF_UART_SSH_ID): cv.use_id(UartSsh),
    cv.Optional(CONF_HOST_KEY): text_sensor.text_sensor_schema(
        icon="mdi:key", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
    ),
}


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_UART_SSH_ID])
    await text_sensor.sub_text_sensors(config, hub=hub)(CONF_HOST_KEY)

import esphome.codegen as cg
from esphome.components import binary_sensor
from esphome.components.const import CONF_CONNECTED
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_CONNECTIVITY, ENTITY_CATEGORY_DIAGNOSTIC
from esphome.types import ConfigType

from . import CONF_HOMEMATICIP_DEVICE_ID, CONNECTED, CONTACT_PUBLISHER, DEVICE_SCHEMA

DEPENDENCIES = ["homematicip"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_CONNECTED): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_CONNECTIVITY,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
    }
).extend(DEVICE_SCHEMA)


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    await CONTACT_PUBLISHER.publish_children(
        device, binary_sensor.sub_binary_sensors(config), {CONF_CONNECTED: CONNECTED}
    )

import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import CONF_COUNT, ENTITY_CATEGORY_DIAGNOSTIC
from esphome.types import ConfigType

from . import CONF_USB_DEVICES_ID, DOMAIN, ICON_USB, USBDevices

DEPENDENCIES = [DOMAIN]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_USB_DEVICES_ID): cv.use_id(USBDevices),
        cv.Required(CONF_COUNT): sensor.sensor_schema(
            icon=ICON_USB,
            accuracy_decimals=0,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_USB_DEVICES_ID])
    sensors = sensor.sub_sensors(config, hub=hub)
    await sensors(CONF_COUNT)

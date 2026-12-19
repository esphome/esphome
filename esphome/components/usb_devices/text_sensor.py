import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import CONF_DEVICES, ENTITY_CATEGORY_DIAGNOSTIC
from esphome.types import ConfigType

from . import (
    CONF_USB_DEVICES_ID,
    DOMAIN,
    ICON_USB,
    USBDevices,
    register_device_text_sensor,
)

DEPENDENCIES = [DOMAIN]

# Every slot is one text sensor; the C++ side tracks this many devices (USB_DEVICES_MAX_DEVICES)
MAX_DEVICES = 16

CONF_HOST_CHANNELS = "host_channels"

DEVICES_SCHEMA = cv.All(
    cv.ensure_list(
        text_sensor.text_sensor_schema(
            icon=ICON_USB,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        )
    ),
    cv.Length(min=1, max=MAX_DEVICES),
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_USB_DEVICES_ID): cv.use_id(USBDevices),
            cv.Optional(CONF_DEVICES): DEVICES_SCHEMA,
            # Host channels of the USB controller in use and in total, as "15/16"; every open pipe holds one
            cv.Optional(CONF_HOST_CHANNELS): text_sensor.text_sensor_schema(
                icon=ICON_USB,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
        }
    ),
    cv.has_at_least_one_key(CONF_DEVICES, CONF_HOST_CHANNELS),
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_USB_DEVICES_ID])
    for device_config in config.get(CONF_DEVICES, []):
        sens = await text_sensor.new_text_sensor(device_config)
        cg.add(register_device_text_sensor(hub, sens))
    await text_sensor.sub_text_sensors(config, hub=hub)(CONF_HOST_CHANNELS)

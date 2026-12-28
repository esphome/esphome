import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import CONF_DEVICES, ENTITY_CATEGORY_DIAGNOSTIC
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import (
    CONF_MAX_DEVICES,
    CONF_USB_DEVICES_ID,
    DOMAIN,
    ICON_USB,
    USBDevices,
    register_device_text_sensor,
)

DEPENDENCIES = [DOMAIN]

# Every slot is one text sensor; the hub's max_devices limits them further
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


def _validate_slots(config: ConfigType) -> None:
    hub_id = config[CONF_USB_DEVICES_ID]
    max_devices = fv.get_declaring_config(hub_id)[CONF_MAX_DEVICES]
    # Every entry of the same hub adds its slots to one list
    entries = fv.platform_entries(
        domain=text_sensor.DOMAIN, platform=DOMAIN, match={CONF_USB_DEVICES_ID: hub_id}
    )
    slots = sum(len(entry.get(CONF_DEVICES, ())) for entry in entries)
    if slots > max_devices:
        raise cv.Invalid(
            f"{slots} device slots configured, but max_devices "
            f"is {max_devices}; raise max_devices or remove slots",
            path=[CONF_DEVICES],
        )


FINAL_VALIDATE_SCHEMA = _validate_slots


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_USB_DEVICES_ID])
    for device_config in config.get(CONF_DEVICES, []):
        sens = await text_sensor.new_text_sensor(device_config)
        cg.add(register_device_text_sensor(hub, sens))
    await text_sensor.sub_text_sensors(config, hub=hub)(CONF_HOST_CHANNELS)

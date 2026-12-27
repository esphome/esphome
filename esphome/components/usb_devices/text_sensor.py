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

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_USB_DEVICES_ID): cv.use_id(USBDevices),
        cv.Required(CONF_DEVICES): cv.All(
            cv.ensure_list(
                text_sensor.text_sensor_schema(
                    icon=ICON_USB,
                    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
                )
            ),
            cv.Length(min=1, max=MAX_DEVICES),
        ),
    }
)


def _validate_slots(config: ConfigType) -> None:
    max_devices = fv.get_declaring_config(config[CONF_USB_DEVICES_ID])[CONF_MAX_DEVICES]
    if len(config[CONF_DEVICES]) > max_devices:
        raise cv.Invalid(
            f"{len(config[CONF_DEVICES])} device slots configured, but max_devices "
            f"is {max_devices}; raise max_devices or remove slots",
            path=[CONF_DEVICES],
        )


FINAL_VALIDATE_SCHEMA = _validate_slots


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_USB_DEVICES_ID])
    for device_config in config[CONF_DEVICES]:
        sens = await text_sensor.new_text_sensor(device_config)
        cg.add(register_device_text_sensor(hub, sens))

"""USB sticks, disks and card readers (USB mass storage) as a storage device."""

import esphome.codegen as cg
from esphome.components import storage, usb_host
from esphome.components.const import CONF_MANUFACTURER, CONF_PID
import esphome.config_validation as cv
from esphome.types import ConfigType

CODEOWNERS = ["@martijnbuts"]
# usb_host installs the USB host library, services its events and limits the variants
AUTO_LOAD = ["usb_host"]
DEPENDENCIES = ["esp32"]

usb_storage_ns = cg.esphome_ns.namespace("usb_storage")
USBStorage = usb_storage_ns.class_(
    "USBStorage", storage.BlockDevice, usb_host.USBClient
)

# Without a filter, an entry takes the first storage device that no other entry uses
CONFIG_SCHEMA = storage.block_device_schema(USBStorage).extend(
    {
        cv.Optional(usb_host.CONF_VID, default=0): cv.hex_uint16_t,
        cv.Optional(CONF_PID, default=0): cv.hex_uint16_t,
        cv.Optional(CONF_MANUFACTURER): cv.string_strict,
        cv.Optional(usb_host.CONF_PRODUCT): cv.string_strict,
    }
)


async def to_code(config: ConfigType) -> None:
    await usb_host.register_usb_client(config)

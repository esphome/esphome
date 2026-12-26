"""USB sticks, disks and card readers (USB mass storage) as a storage device."""

import esphome.codegen as cg
from esphome.components import esp32, storage, usb_host
from esphome.components.const import CONF_MANUFACTURER, CONF_PID
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import DOMAIN

CODEOWNERS = ["@martijnbuts"]
# usb_host installs the USB host library, services its events and limits the variants
AUTO_LOAD = ["usb_host"]
DEPENDENCIES = ["esp32"]

usb_storage_ns = cg.esphome_ns.namespace("usb_storage")
USBStorage = usb_storage_ns.class_(
    "USBStorage", storage.BlockDevice, usb_host.USBClient
)

CONFIG_SCHEMA = cv.All(
    storage.block_device_schema(USBStorage).extend(
        {
            cv.Optional(usb_host.CONF_VID, default=0): cv.hex_uint16_t,
            cv.Optional(CONF_PID, default=0): cv.hex_uint16_t,
            cv.Optional(CONF_MANUFACTURER): cv.string_strict,
            cv.Optional(usb_host.CONF_PRODUCT): cv.string_strict,
        }
    ),
    # The USB host library of ESP-IDF 5 cannot reset the data toggle, which the recovery from an error needs
    esp32.require_idf_version(cv.Version(6, 0, 0), DOMAIN),
)


def _final_validate(config: ConfigType) -> None:
    # Two entries that match the same device could swap places, and with them their filesystems
    usb_host.validate_usb_clients(
        fv.platform_entries(domain=storage.DOMAIN, platform=DOMAIN)
    )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    await usb_host.register_usb_client(config)

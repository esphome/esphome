"""USB sticks, disks and card readers (USB mass storage) as a storage device."""

from esphome.components import esp32, storage
from esphome.components.const import CONF_MANUFACTURER, CONF_PID
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import (
    CONF_PRODUCT,
    CONF_VID,
    DOMAIN,
    USBClient,
    register_usb_client,
    usb_host_ns,
    validate_usb_clients,
)

CODEOWNERS = ["@martijnbuts"]
# usb_host installs the USB host library, services its events and limits the variants
AUTO_LOAD = ["usb_host"]
DEPENDENCIES = ["esp32"]

USBStorage = usb_host_ns.class_("USBStorage", storage.BlockDevice, USBClient)

CONFIG_SCHEMA = cv.All(
    storage.block_device_schema(USBStorage).extend(
        {
            cv.Optional(CONF_VID, default=0): cv.hex_uint16_t,
            cv.Optional(CONF_PID, default=0): cv.hex_uint16_t,
            cv.Optional(CONF_MANUFACTURER): cv.string_strict,
            cv.Optional(CONF_PRODUCT): cv.string_strict,
        }
    ),
    # The USB host library of ESP-IDF 5 cannot reset the data toggle, which the recovery from an error needs
    esp32.require_idf_version(cv.Version(6, 0, 0), "USB storage"),
)


def _final_validate(config: ConfigType) -> None:
    # Two entries that match the same device could swap places, and with them their filesystems
    validate_usb_clients(fv.platform_entries(domain=storage.DOMAIN, platform=DOMAIN))


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    await register_usb_client(config)

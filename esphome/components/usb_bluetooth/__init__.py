"""A USB Bluetooth dongle (HCI over USB) as a usb_host client."""

import esphome.codegen as cg
from esphome.components.const import CONF_MANUFACTURER
from esphome.components.esp32 import (
    VARIANT_ESP32H4,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
    only_on_variant,
)
from esphome.components.usb_host import (
    CONF_INTERFACE_DESCRIPTION,
    CONF_MAX_TRANSFER_REQUESTS,
    CONF_PID,
    CONF_PRODUCT,
    CONF_VID,
    USBClient,
    register_usb_client,
    validate_usb_clients,
)
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.types import ConfigType

DOMAIN = "usb_bluetooth"
CODEOWNERS = ["@martijnbuts"]
DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["usb_host"]
MULTI_CONF = True

# The event read stays queued all the time, and is queued again from its own callback before
# that one's slot is free; the next command can be sent before the last one's slot is free.
MIN_TRANSFER_REQUESTS = 4

usb_bluetooth_ns = cg.esphome_ns.namespace("usb_bluetooth")
USBBluetooth = usb_bluetooth_ns.class_("USBBluetooth", USBClient)


# vid/pid default to 0 (any device): the client then takes the first device with a Bluetooth
# controller interface (class E0, subclass 01, protocol 01) and leaves every other device alone.
CONFIG_SCHEMA = cv.All(
    cv.COMPONENT_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(USBBluetooth),
            cv.Optional(CONF_VID, default=0): cv.hex_uint16_t,
            cv.Optional(CONF_PID, default=0): cv.hex_uint16_t,
            cv.Optional(CONF_MANUFACTURER): cv.string_strict,
            cv.Optional(CONF_PRODUCT): cv.string_strict,
            cv.Optional(CONF_INTERFACE_DESCRIPTION): cv.string_strict,
        }
    ),
    only_on_variant(
        supported=[
            VARIANT_ESP32H4,
            VARIANT_ESP32P4,
            VARIANT_ESP32S2,
            VARIANT_ESP32S3,
            VARIANT_ESP32S31,
        ]
    ),
)


def _final_validate(config: ConfigType) -> ConfigType:
    full = fv.full_config.get()
    instances = full.get(DOMAIN) or []
    # Checked once, for the first entry: two entries that could match the same device would race for it.
    # Other usb_host clients may match the same device: this client only takes a device's Bluetooth
    # controller interface and leaves devices without one alone.
    if instances and config is instances[0]:
        validate_usb_clients(instances)
    usb_host_config = full.get("usb_host") or {}
    if (
        usb_host_config.get(CONF_MAX_TRANSFER_REQUESTS, MIN_TRANSFER_REQUESTS)
        < MIN_TRANSFER_REQUESTS
    ):
        raise cv.Invalid(
            f"usb_bluetooth needs usb_host {CONF_MAX_TRANSFER_REQUESTS} of {MIN_TRANSFER_REQUESTS} or more"
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    await register_usb_client(config)

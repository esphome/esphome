"""A USB Bluetooth dongle (HCI over USB) as a usb_host client."""

import esphome.codegen as cg
from esphome.components.const import CONF_FIRMWARE, CONF_MANUFACTURER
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
    get_max_packet_size,
    register_usb_client,
    validate_usb_clients,
)
import esphome.config_validation as cv
from esphome.const import CONF_ID
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import realtek

DOMAIN = "usb_bluetooth"
CODEOWNERS = ["@martijnbuts"]
DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["usb_host"]
MULTI_CONF = True

CONF_FIRMWARE_CONFIG = "firmware_config"
CONF_REALTEK = "realtek"

# A Realtek download fragment is an HCI command of 3 + 1 + 252 bytes, sent as one control
# transfer behind the 8 byte setup packet: more than the 256 byte transfer buffers hold.
REALTEK_MIN_PACKET_SIZE = 512
# The event read stays queued all the time, and is queued again from its own callback before
# that one's slot is free; the next command can be sent before the last one's slot is free.
MIN_TRANSFER_REQUESTS = 4

usb_bluetooth_ns = cg.esphome_ns.namespace("usb_bluetooth")
USBBluetooth = usb_bluetooth_ns.class_("USBBluetooth", USBClient)
RealtekSetup = usb_bluetooth_ns.class_("RealtekSetup")
RealtekImage = RealtekSetup.class_("Image")


def _read_realtek_firmware(config: ConfigType) -> tuple[dict[int, bytes], int, int]:
    fw = config[CONF_FIRMWARE].read_bytes()
    cfg = (
        config[CONF_FIRMWARE_CONFIG].read_bytes()
        if CONF_FIRMWARE_CONFIG in config
        else None
    )
    return realtek.images(fw, cfg)


def _validate_realtek_firmware(config: ConfigType) -> ConfigType:
    try:
        _read_realtek_firmware(config)
    except realtek.NotFirmware as err:
        raise cv.Invalid(f"{CONF_FIRMWARE}: {err}") from err
    return config


# linux-firmware rtl_bt/<chip>_fw.bin and, where the chip has one, <chip>_config.bin.
# Downloaded into a Realtek controller still running its ROM.
REALTEK_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(RealtekSetup),
            cv.Required(CONF_FIRMWARE): cv.file_,
            cv.Optional(CONF_FIRMWARE_CONFIG): cv.file_,
        }
    ),
    _validate_realtek_firmware,
)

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
            cv.Optional(CONF_REALTEK): REALTEK_SCHEMA,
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
    if CONF_REALTEK in config and get_max_packet_size() < REALTEK_MIN_PACKET_SIZE:
        raise cv.Invalid(
            f"Downloading Realtek firmware sends HCI commands of 256 bytes in one control "
            f"transfer: set usb_host max_packet_size to {REALTEK_MIN_PACKET_SIZE} or more"
        )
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


async def _realtek_to_code(config: ConfigType, var: cg.MockObj) -> None:
    cg.add_define("USE_USB_BLUETOOTH_REALTEK")
    images, lmp_subversion, hci_revision = _read_realtek_firmware(config)
    setup = cg.new_Pvariable(config[CONF_ID], hci_revision)
    storage = cg.static_storage(config[CONF_ID], RealtekImage, len(images))
    cg.add(setup.set_firmware_storage(storage))
    for rom, data in sorted(images.items()):
        # Identical firmware in several entries is stored once
        arr = cg.shared_progmem_array(
            f"{config[CONF_ID].id}_rom{rom}", cg.uint8, list(data)
        )
        cg.add(setup.add_firmware(lmp_subversion, rom, arr, len(data)))
    cg.add(var.set_vendor_setup(setup))


async def to_code(config: ConfigType) -> None:
    var = await register_usb_client(config)
    if (realtek_config := config.get(CONF_REALTEK)) is not None:
        await _realtek_to_code(realtek_config, var)

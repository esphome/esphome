"""An access point for Homematic IP devices, which are paired with the key on their label."""

import hmac
from itertools import count
import re
import secrets
from typing import Any

import esphome.codegen as cg
from esphome.components import time
from esphome.components.packet_interface import (
    CONF_MAX_PACKET_SIZE,
    CONF_PACKET_INTERFACE,
    PacketInterface,
    interface_layers,
)
from esphome.components.packet_interface.layers import CONF_ADDRESSING, STACK_ORDER
import esphome.config_validation as cv
from esphome.const import CONF_DEVICES, CONF_ID, CONF_TIME_ID
from esphome.core import HexInt
from esphome.types import ConfigType

AUTO_LOAD = ["aes_ccm"]
CODEOWNERS = ["@RaHehl"]
DEPENDENCIES = ["packet_interface", "time"]
DOMAIN = "homematicip"

CONF_HOMEMATICIP_DEVICE_ID = "homematicip_device_id"
CONF_NETWORK_KEY = "network_key"
CONF_QR_CODE = "qr_code"

MAX_PACKET_SIZE = 61

homematicip_ns = cg.esphome_ns.namespace("homematicip")
HomematicIP = homematicip_ns.class_("HomematicIP", cg.Component)
Device = homematicip_ns.class_("Device")

_register_device = cg.slot_list("HOMEMATICIP_DEVICE_COUNT", "register_device", DOMAIN)

_QR_CODE = re.compile(r"[0-9A-Z]{4}SG([0-9A-F]{24})DLK([0-9A-F]{32})")


def _suggest_network_key(config: ConfigType) -> ConfigType:
    """Everyone needs a key of their own, so there is no default but a new one to copy."""
    if isinstance(config, dict) and config.get(CONF_NETWORK_KEY) is None:
        raise cv.Invalid(
            f"'{CONF_NETWORK_KEY}' is required. Here is a new random one for you:\n\n"
            f"  {CONF_NETWORK_KEY}: {secrets.token_hex(16)}\n\n"
            "Keep it, as with another key all devices have to be paired again",
            path=[CONF_NETWORK_KEY],
        )
    return config


def _validate_qr_code(value: Any) -> str:
    value = cv.string_strict(value).strip().upper()
    if not _QR_CODE.fullmatch(value):
        raise cv.Invalid(
            "This is not the QR code of a Homematic IP device. Its text has 4 characters, 'SG', 24 hexadecimal digits, "
            "'DLK' and 32 hexadecimal digits"
        )
    return value


def _validate_unique(devices: list[ConfigType]) -> list[ConfigType]:
    sgtins = {_QR_CODE.fullmatch(device[CONF_QR_CODE])[1] for device in devices}
    if len(sgtins) < len(devices):
        raise cv.Invalid("A device is in the list more than once")
    return devices


CONFIG_SCHEMA = cv.All(
    _suggest_network_key,
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(HomematicIP),
            cv.GenerateID(CONF_PACKET_INTERFACE): cv.use_id(PacketInterface),
            cv.GenerateID(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
            cv.Required(CONF_NETWORK_KEY): cv.sensitive(cv.bind_key),
            cv.Required(CONF_DEVICES): cv.All(
                cv.ensure_list(
                    {
                        cv.GenerateID(): cv.declare_id(Device),
                        cv.Required(CONF_QR_CODE): cv.sensitive(_validate_qr_code),
                    }
                ),
                cv.Length(min=1),
                _validate_unique,
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
)


def _final_validate(config: ConfigType) -> None:
    link = interface_layers(config[CONF_PACKET_INTERFACE])
    layers = {CONF_ADDRESSING, *(kind.key for kind in STACK_ORDER)}
    # The id can also be that of an addressing peer, which has no size
    if layers & link.keys() or link.get(CONF_MAX_PACKET_SIZE, 0) < MAX_PACKET_SIZE:
        raise cv.Invalid(
            f"Homematic IP needs a packet interface with a '{CONF_MAX_PACKET_SIZE}' of at least {MAX_PACKET_SIZE} and "
            f"without layers such as '{CONF_ADDRESSING}', which the devices do not know",
            path=[CONF_PACKET_INTERFACE],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


def derive_address(network_key: bytes, name: bytes, used: set[int]) -> int:
    """A radio address that depends only on the configuration, so that a new board can replace a broken one."""
    digests = (hmac.digest(network_key, name + bytes([i]), "sha256") for i in count())
    # Addresses from 0xF00000 are for groups
    addresses = (int.from_bytes(i[:4], "big") % 0xEFFFFF + 1 for i in digests)
    address = next(i for i in addresses if i not in used)
    used.add(address)
    return address


async def to_code(config: ConfigType) -> None:
    interface = await cg.get_variable(config[CONF_PACKET_INTERFACE])
    clock = await cg.get_variable(config[CONF_TIME_ID])
    network_key = bytes.fromhex(config[CONF_NETWORK_KEY])
    used: set[int] = set()
    hub = await cg.new_component(
        config,
        interface,
        clock,
        HexInt(derive_address(network_key, b"access point", used)),
        cg.ArrayInitializer(*network_key),
    )
    for device in config[CONF_DEVICES]:
        sgtin, label_key = map(
            bytes.fromhex, _QR_CODE.fullmatch(device[CONF_QR_CODE]).groups()
        )
        var = cg.new_Pvariable(
            device[CONF_ID],
            HexInt(derive_address(network_key, sgtin, used)),
            cg.ArrayInitializer(*sgtin),
            cg.ArrayInitializer(*label_key),
        )
        cg.add(_register_device(hub, var))

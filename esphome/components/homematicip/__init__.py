"""An access point for Homematic IP devices, which are paired with the key on their label."""

from collections.abc import Callable
import hmac
import re

from esphome import automation, preferences
import esphome.codegen as cg
from esphome.components import time
from esphome.components.packet_interface import (
    CONF_MAX_PACKET_SIZE,
    CONF_PACKET_INTERFACE,
    PacketInterface,
    final_validate_interface,
    interface_has_layer,
    interface_layers,
)
from esphome.components.packet_interface.layers import CONF_ADDRESSING, STACK_ORDER
from esphome.config import iter_ids
import esphome.config_validation as cv
from esphome.const import (
    CONF_CODE,
    CONF_DEVICES,
    CONF_ID,
    CONF_MODEL,
    CONF_NUMBER,
    CONF_TIME_ID,
)
from esphome.core import HexInt, Lambda
import esphome.final_validate as fv
from esphome.types import ConfigType

AUTO_LOAD = ["aes_ccm"]
CODEOWNERS = ["@RaHehl"]
DEPENDENCIES = ["packet_interface", "time"]
DOMAIN = "homematicip"

CONF_HOMEMATICIP_DEVICE_ID = "homematicip_device_id"
CONF_NETWORK_KEY = "network_key"
CONF_SETTING_ID = "setting_id"

MAX_DEVICES = 255
MAX_PACKET_SIZE = 61
PAIR_ACTION = "homematicip.pair"
# The text of a QR code, as Label::parse() in pairing.cpp reads it: 4 characters, "SG", 24 hexadecimal digits, "DLK"
# and 32 hexadecimal digits. More may follow.
_CODE_PATTERN = re.compile(rb".{4}SG[0-9A-Fa-f]{24}DLK[0-9A-Fa-f]{32}", re.DOTALL)
# The kind of a device, its type, which the log shows when it asks to be paired, and the channel that reports its state.
# The next channel takes the commands. The verbose log shows what a device sends.
MODELS = {
    "bosch-room-thermostat": ("thermostat", 397, 1),
    "bosch-light-control": ("relay", 355, 3),
}

homematicip_ns = cg.esphome_ns.namespace("homematicip")
HomematicIP = homematicip_ns.class_("HomematicIP", cg.Component)
Device = homematicip_ns.class_("Device")
Setting = homematicip_ns.class_("Setting")
Status = homematicip_ns.struct("Status")

DEVICE_SCHEMA = {cv.GenerateID(CONF_HOMEMATICIP_DEVICE_ID): cv.use_id(Device)}
STATUS_PUBLISHER = cg.HubFunction("status", cg.bool_, [(Status.const_ref(), "status")])
STATUS = STATUS_PUBLISHER.param("status")
# Entities of a setting add a call that takes its value
SETTING_PUBLISHER = cg.HubFunction("value", cg.void, [(cg.uint16, "value")])
SETTING_VALUE = SETTING_PUBLISHER.param("value")
_register_device = cg.slot_list("HOMEMATICIP_DEVICE_COUNT", "register_device", DOMAIN)


def final_validate_kind(kind: str) -> Callable[[ConfigType], None]:
    """Final validation for an entity that needs a device of this kind."""

    def validate(config: ConfigType) -> None:
        model = fv.get_declaring_config(config[CONF_HOMEMATICIP_DEVICE_ID])[CONF_MODEL]
        if MODELS[model][0] != kind:
            raise cv.Invalid(
                f"This needs a {kind}, but '{model}' is a {MODELS[model][0]}",
                path=[CONF_HOMEMATICIP_DEVICE_ID],
            )

    return validate


SETTING_SCHEMA = {cv.GenerateID(CONF_SETTING_ID): cv.declare_id(Setting)}


def new_setting(config: ConfigType, device: cg.MockObj, *address: int) -> cg.MockObj:
    """Create a setting. The address is its channel, list, index and size in bytes."""
    preferences.reserve_preferences(1, 10, in_flash=True)
    return cg.new_Pvariable(config[CONF_SETTING_ID], device, *address)


def _validate_unique(devices: list[ConfigType]) -> list[ConfigType]:
    if len({device[CONF_NUMBER] for device in devices}) < len(devices):
        raise cv.Invalid("Each device needs a number of its own")
    return devices


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(HomematicIP),
        cv.GenerateID(CONF_PACKET_INTERFACE): cv.use_id(PacketInterface),
        cv.GenerateID(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
        cv.Required(CONF_NETWORK_KEY): cv.bind_key(name="Network key"),
        cv.Required(CONF_DEVICES): cv.All(
            cv.ensure_list(
                {
                    cv.GenerateID(): cv.declare_id(Device),
                    cv.Required(CONF_NUMBER): cv.int_range(1, MAX_DEVICES),
                    cv.Required(CONF_MODEL): cv.one_of(*MODELS, lower=True),
                }
            ),
            cv.Length(min=1),
            _validate_unique,
        ),
    }
).extend(cv.COMPONENT_SCHEMA)


def _validate_code(value: object) -> str:
    value = cv.string_strict(value)
    if not _CODE_PATTERN.match(value.encode()):
        raise cv.Invalid(
            "Not the text of a Homematic IP QR code, which has 'SG', 24 hexadecimal digits, 'DLK' and 32 more"
        )
    return value


def _final_validate(config: ConfigType) -> None:
    interface = config[CONF_PACKET_INTERFACE]
    layers = (CONF_ADDRESSING, *(kind.key for kind in STACK_ORDER))
    # The id can also be that of an addressing peer, which has no size
    size = interface_layers(interface).get(CONF_MAX_PACKET_SIZE, 0)
    has_layer = any(interface_has_layer(interface, layer) for layer in layers)
    if has_layer or size < MAX_PACKET_SIZE:
        raise cv.Invalid(
            f"Homematic IP needs a '{CONF_MAX_PACKET_SIZE}' of at least {MAX_PACKET_SIZE} and no layers such as '{CONF_ADDRESSING}'",
            path=[CONF_PACKET_INTERFACE],
        )
    numbers = {device[CONF_NUMBER] for device in config[CONF_DEVICES]}
    full_config = fv.full_config.get()
    for _, path in iter_ids(full_config):
        if path[-2:] != [PAIR_ACTION, CONF_ID]:
            continue
        action = full_config.get_config_for_path(path[:-1])
        number = action[CONF_NUMBER]
        if not isinstance(number, Lambda) and number not in numbers:
            raise cv.Invalid(
                f"Device {number} is not in the '{CONF_DEVICES}' of '{DOMAIN}'",
                path=[cv.ROOT_CONFIG_PATH, *path[:-1], CONF_NUMBER],
            )


FINAL_VALIDATE_SCHEMA = cv.All(
    final_validate_interface(CONF_PACKET_INTERFACE), _final_validate
)


async def to_code(config: ConfigType) -> None:
    interface = await cg.get_variable(config[CONF_PACKET_INTERFACE])
    clock = await cg.get_variable(config[CONF_TIME_ID])
    network_key = bytes.fromhex(config[CONF_NETWORK_KEY])
    # Depends only on the configuration, so that a new board can replace a broken one. Those from 0xF00000 are for groups.
    digest = hmac.digest(network_key, b"access point", "sha256")
    address = int.from_bytes(digest[:4], "big") % (0xF00000 - MAX_DEVICES - 1) + 1
    hub = await cg.new_component(
        config, interface, clock, HexInt(address), cg.ArrayInitializer(*network_key)
    )
    preferences.reserve_preferences(1, 4, in_flash=True)
    for device in config[CONF_DEVICES]:
        device_address = HexInt(address + device[CONF_NUMBER])
        _, type_, channel = MODELS[device[CONF_MODEL]]
        var = cg.new_Pvariable(device[CONF_ID], device_address, type_, channel)
        cg.add(_register_device(hub, var))


PAIR_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(HomematicIP),
        cv.Required(CONF_NUMBER): cv.templatable(cv.int_range(1, MAX_DEVICES)),
        cv.Required(CONF_CODE): cv.templatable(cv.sensitive(_validate_code)),
    }
)
automation.register_apply_action(
    PAIR_ACTION,
    PAIR_SCHEMA,
    automation.ApplyCall(
        "pair({}, {})", ((CONF_NUMBER, cg.uint32), (CONF_CODE, cg.std_string))
    ),
)

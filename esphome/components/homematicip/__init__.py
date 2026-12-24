"""An access point for Homematic IP devices, which are paired with the key on their label."""

import hmac
import secrets

from esphome import automation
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
from esphome.const import (
    CONF_CODE,
    CONF_DEVICES,
    CONF_ID,
    CONF_MODEL,
    CONF_NUMBER,
    CONF_TIME_ID,
)
from esphome.core import HexInt
from esphome.types import ConfigType

AUTO_LOAD = ["aes_ccm"]
CODEOWNERS = ["@RaHehl"]
DEPENDENCIES = ["packet_interface", "time"]
DOMAIN = "homematicip"

CONF_HOMEMATICIP_DEVICE_ID = "homematicip_device_id"
CONF_NETWORK_KEY = "network_key"

MAX_DEVICES = 255
# With the type that they send when they ask to be paired
MODELS = {"bosch_light_control": 355, "hmip-bsm": 288}
MAX_PACKET_SIZE = 61

homematicip_ns = cg.esphome_ns.namespace("homematicip")
HomematicIP = homematicip_ns.class_("HomematicIP", cg.Component)
Device = homematicip_ns.class_("Device")

_register_device = cg.slot_list("HOMEMATICIP_DEVICE_COUNT", "register_device", DOMAIN)


def _suggest_network_key(config: ConfigType) -> ConfigType:
    """Everyone needs a key of their own, so there is no default but a new one to copy."""
    if isinstance(config, dict) and config.get(CONF_NETWORK_KEY) is None:
        raise cv.Invalid(
            f"'{CONF_NETWORK_KEY}' is required. Here is a new random one for you:\n\n"
            f"  {CONF_NETWORK_KEY}: {secrets.token_hex(16)}\n",
            path=[CONF_NETWORK_KEY],
        )
    return config


def _validate_unique(devices: list[ConfigType]) -> list[ConfigType]:
    if len({device[CONF_NUMBER] for device in devices}) < len(devices):
        raise cv.Invalid("Each device needs a number of its own")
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
                        cv.Required(CONF_NUMBER): cv.int_range(1, MAX_DEVICES),
                        cv.Required(CONF_MODEL): cv.enum(MODELS, lower=True),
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
    for device in config[CONF_DEVICES]:
        device_address = HexInt(address + device[CONF_NUMBER])
        var = cg.new_Pvariable(device[CONF_ID], device_address, device[CONF_MODEL])
        cg.add(_register_device(hub, var))


automation.register_apply_action(
    "homematicip.pair",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(HomematicIP),
            cv.Required(CONF_NUMBER): cv.templatable(cv.int_range(1, MAX_DEVICES)),
            cv.Required(CONF_CODE): cv.templatable(cv.sensitive(cv.string_strict)),
        }
    ),
    automation.ApplyCall(
        "pair({}, {})", ((CONF_NUMBER, cg.uint32), (CONF_CODE, cg.std_string))
    ),
)

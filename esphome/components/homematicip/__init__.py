"""An access point for Homematic IP devices, which are paired with the key on their label."""

from collections.abc import Callable
from dataclasses import dataclass, field
import hmac
import math
import re
from typing import Any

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
    CONF_CHANNEL,
    CONF_CODE,
    CONF_CUSTOM,
    CONF_DEVICES,
    CONF_DURATION,
    CONF_ID,
    CONF_INDEX,
    CONF_MESSAGE,
    CONF_MODEL,
    CONF_NUMBER,
    CONF_ON_MESSAGE,
    CONF_SIZE,
    CONF_TEMPERATURE_OFFSET,
    CONF_TIME_ID,
    CONF_TYPE,
    CONF_VALUE,
)
from esphome.core import HexInt, Lambda, core_data_accessor
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.types import ConfigType

AUTO_LOAD = ["aes_ccm"]
CODEOWNERS = ["@RaHehl"]
DEPENDENCIES = ["packet_interface", "time"]
DOMAIN = "homematicip"

CONF_CHILD_LOCK = "child_lock"
CONF_HEATING_TYPE = "heating_type"
CONF_HOMEMATICIP_DEVICE_ID = "homematicip_device_id"
CONF_LIST = "list"
CONF_NETWORK_KEY = "network_key"
CONF_RUNNING_TIME_DOWN = "running_time_down"
CONF_RUNNING_TIME_UP = "running_time_up"
CONF_SLAT_TIME = "slat_time"
CONF_TURN_ON_AFTER_POWER_FAILURE = "turn_on_after_power_failure"
CONF_VALVE_TYPE = "valve_type"

KIND_CONTACT = "door/window contact"
KIND_RELAY = "relay"
KIND_SHUTTER = "shutter"
KIND_THERMOSTAT = "thermostat"
KIND_VALVES = "valve actuator"
KIND_CUSTOM = "device of a custom model"
TYPE_RELAY = "relay"
MODEL_PLUG = "bosch-smart-plug"
MAX_DEVICES = 255
MAX_PACKET_SIZE = 61
PAIR_ACTION = "homematicip.pair"
READ_SETTINGS_ACTION = "homematicip.read_settings"
SEND_MESSAGE_ACTION = "homematicip.send_message"
UNPAIR_ACTION = "homematicip.unpair"
WRITE_SETTING_ACTION = "homematicip.write_setting"
TURN_ON_FOR_ACTION = "homematicip.turn_on_for"
_CUSTOM_ACTIONS = (READ_SETTINGS_ACTION, SEND_MESSAGE_ACTION, WRITE_SETTING_ACTION)
# The text of a QR code, as Label::parse() in pairing.cpp reads it: 4 characters, "SG", 24 hexadecimal digits, "DLK"
# and 32 hexadecimal digits. More may follow.
_CODE_PATTERN = re.compile(rb".{4}SG[0-9A-Fa-f]{24}DLK[0-9A-Fa-f]{32}", re.DOTALL)
# A command as the log shows it: the type with any flags, a number, and up to 7 bytes, as Device::send_message() reads it
_COMMAND_PATTERN = re.compile(r"[048Cc]6[0-9A-Fa-f]{2}([0-9A-Fa-f]{2}){1,7}")
# Each model has a kind, which the entities check, a type, which the log shows when a device asks to be paired, a channel
# that reports its state, and the number of buttons that it can be linked with. The next channel takes the commands,
# except for a valve actuator, which has a valve in each of its first 8 channels. The verbose log shows what a device
# sends.
MODELS = {
    "bosch-thermostat-230v": (KIND_THERMOSTAT, 397, 1, 0),
    "bosch-light-control": (KIND_RELAY, 355, 3, 2),
    "bosch-shutter-control": (KIND_SHUTTER, 354, 3, 2),
    MODEL_PLUG: (KIND_RELAY, 273, 2, 0),
    "bosch-door-window-contact": (KIND_CONTACT, 257, 1, 0),
    "hmip-falmot-c8": (KIND_VALVES, 592, 1, 0),
    # Any device. The log shows its messages, and automations get them.
    CONF_CUSTOM: (KIND_CUSTOM, 0, 0, 0),
}
# Channel, list, index and size in bytes of each setting that a device keeps in its memory
SETTINGS = {
    CONF_CHILD_LOCK: (0, 0, 13, 1),
    CONF_HEATING_TYPE: (8, 3, 55, 1),
    CONF_RUNNING_TIME_DOWN: (3, 1, 157, 2),
    CONF_RUNNING_TIME_UP: (3, 1, 159, 2),
    CONF_TEMPERATURE_OFFSET: (1, 1, 49, 1),
    CONF_TURN_ON_AFTER_POWER_FAILURE: (3, 1, 145, 1),
    CONF_VALVE_TYPE: (8, 1, 25, 1),
    CONF_SLAT_TIME: (3, 1, 163, 2),
}
# Settings that a kind of device needs, with their options in the order of their values
REQUIRED_SETTINGS = {
    KIND_CONTACT: {},
    KIND_RELAY: {},
    KIND_SHUTTER: {},
    KIND_THERMOSTAT: {
        CONF_HEATING_TYPE: (
            "floor_heating",
            "floor_heating_low_energy",
            "radiator",
            "passive_convector",
            "active_convector",
        ),
        CONF_VALVE_TYPE: ("normally_closed", "normally_open"),
    },
    KIND_VALVES: {},
    KIND_CUSTOM: {},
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
BUTTON_PUBLISHER = cg.HubFunction(
    "button",
    cg.void,
    [(cg.uint8, "channel"), (cg.bool_, "is_long")],
    define="USE_HOMEMATICIP_BUTTON_PUBLISHER",
)
BUTTON_CHANNEL = BUTTON_PUBLISHER.param("channel")
IS_LONG = BUTTON_PUBLISHER.param("is_long")
CONTACT_PUBLISHER = cg.HubFunction(
    "contact",
    cg.void,
    [(cg.bool_, "connected"), (cg.float_, "rssi")],
    define="USE_HOMEMATICIP_CONTACT_PUBLISHER",
)
CONNECTED = CONTACT_PUBLISHER.param("connected")
RSSI = CONTACT_PUBLISHER.param("rssi")
_register_device = cg.slot_list("HOMEMATICIP_DEVICE_COUNT", "register_device", DOMAIN)


def final_model(config: ConfigType) -> str:
    """The model of the device that an entity belongs to, for final validation."""
    return fv.get_declaring_config(config[CONF_HOMEMATICIP_DEVICE_ID])[CONF_MODEL]


def final_validate_kind(kind: str) -> Callable[[ConfigType], None]:
    """Final validation for an entity that needs a device of this kind."""

    def validate(config: ConfigType) -> None:
        model = final_model(config)
        if (actual := MODELS[model][0]) != kind:
            raise cv.Invalid(
                f"This needs a {kind}, but '{model}' is a {actual}",
                path=[CONF_HOMEMATICIP_DEVICE_ID],
            )

    return validate


def final_validate_model(model: str) -> Callable[[ConfigType], None]:
    """Final validation for an entity that only this model has."""

    def validate(config: ConfigType) -> None:
        if (actual := final_model(config)) != model:
            raise cv.Invalid(
                f"This needs a '{model}', but the device is a '{actual}'",
                path=[CONF_HOMEMATICIP_DEVICE_ID],
            )

    return validate


@dataclass
class HomematicIPData:
    settings: dict[str, cg.MockObj] = field(default_factory=dict)


_get_data = core_data_accessor(DOMAIN, HomematicIPData)


def _create_setting(name: str, device: cg.MockObj, *args: int) -> cg.MockObj:
    settings = _get_data().settings
    if name not in settings:
        cg.add_define("USE_HOMEMATICIP_SETTINGS")
        settings[name] = cg.new_Pvariable(
            cg.unique_global_id(name, Setting), device, *args
        )
    return settings[name]


def get_setting(device: cg.MockObj, key: str) -> cg.MockObj:
    """Return a setting of a device, and create it for the first who needs it."""
    name = f"{device}_{key}_setting"
    if name not in _get_data().settings:
        preferences.reserve_preferences(1, 10, in_flash=True)
    return _create_setting(name, device, *SETTINGS[key])


def _validate_unique(devices: list[ConfigType]) -> list[ConfigType]:
    if len({device[CONF_NUMBER] for device in devices}) < len(devices):
        raise cv.Invalid("Each device needs a number of its own")
    return devices


# By default, the device allows two seconds to turn the slats of a blind. So it moves a shutter up too far and back
# again, and never opens it completely. The time is sent in steps of 10 ms. The two highest of its 16 bits are the unit.
_SLAT_SCHEMA = {
    cv.Optional(CONF_SLAT_TIME, default="0s"): cv.time_period_range(
        cv.positive_time_period_milliseconds, max="60s"
    )
}


# The hub asks for the values of this channel when it starts, and when a device only confirms a command
_CUSTOM_SCHEMA = {
    cv.Optional(CONF_CHANNEL): cv.int_range(0, 15),
    cv.Optional(CONF_ON_MESSAGE): automation.validate_synchronous_automation(
        "homematicip on_message", "message"
    ),
}
_KIND_SCHEMAS = {KIND_SHUTTER: _SLAT_SCHEMA, KIND_CUSTOM: _CUSTOM_SCHEMA}


def _device_schema(kind: str) -> cv.Schema:
    return cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(Device),
            cv.Required(CONF_NUMBER): cv.int_range(1, MAX_DEVICES),
            # Required, as a wrong valve type heats when it should not
            **{
                cv.Required(key): cv.one_of(*options, lower=True, space="_")
                for key, options in REQUIRED_SETTINGS[kind].items()
            },
            **_KIND_SCHEMAS.get(kind, {}),
        }
    )


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(HomematicIP),
        cv.GenerateID(CONF_PACKET_INTERFACE): cv.use_id(PacketInterface),
        cv.GenerateID(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
        cv.Required(CONF_NETWORK_KEY): cv.bind_key(name="Network key"),
        cv.Required(CONF_DEVICES): cv.All(
            cv.ensure_list(
                cv.typed_schema(
                    {
                        model: _device_schema(kind)
                        for model, (kind, *_) in MODELS.items()
                    },
                    key=CONF_MODEL,
                    lower=True,
                )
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


def _validate_command(value: object) -> str:
    # YAML reads digits without quotes as a number
    if not isinstance(value, str) or not _COMMAND_PATTERN.fullmatch(value):
        raise cv.Invalid(
            'Not a command as the log shows it, in quotes, such as "86090201c8". It starts with 86 and has 6 to 18 characters without spaces'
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
    for id_, path in iter_ids(full_config):
        tail = path[-2:]
        # Only the relay's switch or light notices when the device ignores the command
        if tail == [TURN_ON_FOR_ACTION, CONF_ID] and not (
            fv.platform_entries(
                domain="switch",
                platform=DOMAIN,
                match={CONF_HOMEMATICIP_DEVICE_ID: id_, CONF_TYPE: TYPE_RELAY},
            )
            or fv.platform_entries(
                domain="light", platform=DOMAIN, match={CONF_HOMEMATICIP_DEVICE_ID: id_}
            )
        ):
            raise cv.Invalid(
                f"'{TURN_ON_FOR_ACTION}' needs a relay switch or a light for the same device",
                path=[cv.ROOT_CONFIG_PATH, *path],
            )
        if (
            tail[0] in _CUSTOM_ACTIONS
            and tail[1:] == [CONF_ID]
            and fv.get_declaring_config(id_)[CONF_MODEL] != CONF_CUSTOM
        ):
            raise cv.Invalid(
                f"'{tail[0]}' needs a device of model '{CONF_CUSTOM}', as others have entities for what they can do",
                path=[cv.ROOT_CONFIG_PATH, *path],
            )
        if tail not in ([PAIR_ACTION, CONF_ID], [UNPAIR_ACTION, CONF_ID]):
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
    custom_devices = []
    for device in config[CONF_DEVICES]:
        device_address = HexInt(address + device[CONF_NUMBER])
        kind, type_, channel, _ = MODELS[device[CONF_MODEL]]
        channel = device.get(CONF_CHANNEL, channel)
        args = [device_address, type_, channel]
        if kind == KIND_CONTACT:  # It sleeps
            cg.add_define("USE_HOMEMATICIP_SLEEPING")
            args.append(True)
        var = cg.new_Pvariable(device[CONF_ID], *args)
        cg.add(_register_device(hub, var))
        if kind == KIND_CUSTOM:
            cg.add_define("USE_HOMEMATICIP_CUSTOM")
            custom_devices.append((var, device))
        for key, options in REQUIRED_SETTINGS[kind].items():
            cg.add(get_setting(var, key).set_initial(options.index(device[key])))
        if (slat_time := device.get(CONF_SLAT_TIME)) is not None:
            steps = math.ceil(slat_time.total_milliseconds / 10)
            cg.add(get_setting(var, CONF_SLAT_TIME).set_initial(steps))
    # After all devices exist, as an automation may use one that is listed later
    for var, device in custom_devices:
        for conf in device.get(CONF_ON_MESSAGE, []):
            await automation.build_callback_automation(
                var, "add_on_message_callback", [(cg.byte_span, "message")], conf
            )


UNPAIR_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(HomematicIP),
        cv.Required(CONF_NUMBER): cv.templatable(cv.int_range(1, MAX_DEVICES)),
    }
)
PAIR_SCHEMA = UNPAIR_SCHEMA.extend(
    {cv.Required(CONF_CODE): cv.templatable(cv.sensitive(_validate_code))}
)
automation.register_apply_action(
    PAIR_ACTION,
    PAIR_SCHEMA,
    automation.ApplyCall(
        "pair({}, {})", ((CONF_NUMBER, cg.uint32), (CONF_CODE, cg.std_string))
    ),
)

_unpair_builder = automation.apply_action_builder(
    UNPAIR_ACTION,
    UNPAIR_SCHEMA,
    automation.ApplyCall("unpair({})", ((CONF_NUMBER, cg.uint32),)),
)


@automation.register_action(
    UNPAIR_ACTION, automation.ApplyAction, UNPAIR_SCHEMA, synchronous=True
)
async def unpair_to_code(*args: Any, **kwargs: Any) -> MockObj:
    # Only configs that unpair get the code for it
    cg.add_define("USE_HOMEMATICIP_UNPAIR")
    return await _unpair_builder(*args, **kwargs)


automation.register_apply_action(
    TURN_ON_FOR_ACTION,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(Device),
            cv.Required(CONF_DURATION): cv.templatable(
                cv.time_period_range(
                    cv.positive_time_period_milliseconds, min="1s", max="24h"
                )
            ),
        }
    ),
    automation.ApplyCall("turn_on_for({})", ((CONF_DURATION, cg.uint32),)),
)

automation.register_apply_action(
    SEND_MESSAGE_ACTION,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(Device),
            cv.Required(CONF_MESSAGE): cv.templatable(_validate_command),
        }
    ),
    automation.ApplyCall("send_message({})", ((CONF_MESSAGE, cg.std_string),)),
)

_SETTINGS_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(Device),
        cv.Required(CONF_CHANNEL): cv.templatable(cv.uint8_t),
        cv.Required(CONF_LIST): cv.templatable(cv.uint8_t),
    }
)
_read_settings_builder = automation.apply_action_builder(
    READ_SETTINGS_ACTION,
    _SETTINGS_SCHEMA,
    automation.ApplyCall(
        "read_settings({}, {})", ((CONF_CHANNEL, cg.uint8), (CONF_LIST, cg.uint8))
    ),
)


@automation.register_action(
    READ_SETTINGS_ACTION, automation.ApplyAction, _SETTINGS_SCHEMA, synchronous=True
)
async def read_settings_to_code(*args: Any, **kwargs: Any) -> MockObj:
    cg.add_define("USE_HOMEMATICIP_SETTINGS")
    return await _read_settings_builder(*args, **kwargs)


def _validate_setting(config: ConfigType) -> ConfigType:
    size = config[CONF_SIZE]
    if isinstance(size, Lambda):
        return config
    value = config[CONF_VALUE]
    if not isinstance(value, Lambda) and value >= 1 << 8 * size:
        raise cv.Invalid(f"{value} does not fit into {size} byte(s)", path=[CONF_VALUE])
    index = config[CONF_INDEX]
    if not isinstance(index, Lambda) and index + size > 256:
        raise cv.Invalid("The last byte would be after index 255", path=[CONF_INDEX])
    return config


_WRITE_SETTING_SCHEMA = cv.All(
    _SETTINGS_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): cv.templatable(cv.uint8_t),
            cv.Required(CONF_VALUE): cv.templatable(cv.uint16_t),
            cv.Optional(CONF_SIZE, default=1): cv.templatable(cv.int_range(1, 2)),
        }
    ),
    _validate_setting,
)
_write_setting_builder = automation.apply_action_builder(
    WRITE_SETTING_ACTION,
    _WRITE_SETTING_SCHEMA,
    automation.ApplyCall(
        "write_setting({}, {}, {}, {}, {})",
        tuple(
            (key, cg.uint32)
            for key in (CONF_CHANNEL, CONF_LIST, CONF_INDEX, CONF_VALUE, CONF_SIZE)
        ),
    ),
)


@automation.register_action(
    WRITE_SETTING_ACTION,
    automation.ApplyAction,
    _WRITE_SETTING_SCHEMA,
    synchronous=True,
)
async def write_setting_to_code(
    config: ConfigType, *args: Any, **kwargs: Any
) -> MockObj:
    device = await cg.get_variable(config[CONF_ID])
    _create_setting(
        f"{device}_written_setting", device, 0, 0, 0, 1
    )  # Each call sets its place
    return await _write_setting_builder(config, *args, **kwargs)

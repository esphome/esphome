"""ESPHome packet transport component."""

from collections.abc import Callable
from dataclasses import dataclass, field
import hashlib
import logging
import struct
from typing import Any

import esphome.codegen as cg
from esphome.components.binary_sensor import BinarySensor
from esphome.components.const import CONF_PROVIDER, CONF_REMOTE_ID
from esphome.components.sensor import Sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_BINARY_SENSORS,
    CONF_ENCRYPTION,
    CONF_ID,
    CONF_INTERNAL,
    CONF_KEY,
    CONF_NAME,
    CONF_PLATFORM,
    CONF_SENSORS,
)
from esphome.core import ID, core_data_accessor
from esphome.cpp_generator import MockObj, MockObjClass
from esphome.types import ConfigType

CODEOWNERS = ["@clydebarrow"]
AUTO_LOAD = ["xxtea"]

packet_transport_ns = cg.esphome_ns.namespace("packet_transport")
PacketTransport = packet_transport_ns.class_("PacketTransport", cg.PollingComponent)

IS_PLATFORM_COMPONENT = True

DOMAIN = "packet_transport"
CONF_BROADCAST = "broadcast"
CONF_BROADCAST_ID = "broadcast_id"
CONF_PROVIDERS = "providers"
CONF_PING_PONG_ENABLE = "ping_pong_enable"
CONF_PING_PONG_RECYCLE_TIME = "ping_pong_recycle_time"
CONF_ROLLING_CODE_ENABLE = "rolling_code_enable"
CONF_TRANSPORT_ID = "transport_id"


_LOGGER = logging.getLogger(__name__)


def sensor_validation(cls: MockObjClass) -> Callable[[Any], Any]:
    return cv.maybe_simple_value(
        cv.Schema(
            {
                cv.Required(CONF_ID): cv.use_id(cls),
                cv.Optional(CONF_BROADCAST_ID): cv.validate_id_name,
            }
        ),
        key=CONF_ID,
    )


def provider_name_validate(value: Any) -> str:
    value = cv.valid_name(value)
    if "_" in value:
        _LOGGER.warning(
            "Device names typically do not contain underscores - did you mean to use a hyphen in '%s'?",
            value,
        )
    return value


ENCRYPTION_SCHEMA = {
    cv.Optional(CONF_ENCRYPTION): cv.maybe_simple_value(
        cv.Schema(
            {
                cv.Required(CONF_KEY): cv.sensitive(cv.string),
            }
        ),
        key=CONF_KEY,
    )
}

PROVIDER_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NAME): provider_name_validate,
    }
).extend(ENCRYPTION_SCHEMA)


def validate_(config: ConfigType) -> ConfigType:
    if CONF_ENCRYPTION in config:
        if CONF_SENSORS not in config and CONF_BINARY_SENSORS not in config:
            raise cv.Invalid("No sensors or binary sensors to encrypt")
    elif config[CONF_ROLLING_CODE_ENABLE]:
        raise cv.Invalid("Rolling code requires an encryption key")
    if config[CONF_PING_PONG_ENABLE] and not any(
        CONF_ENCRYPTION in p for p in config.get(CONF_PROVIDERS) or ()
    ):
        raise cv.Invalid("Ping-pong requires at least one encrypted provider")
    return config


TRANSPORT_SCHEMA = (
    cv.polling_component_schema("15s")
    .extend(
        {
            cv.Optional(CONF_ROLLING_CODE_ENABLE, default=False): cv.boolean,
            cv.Optional(CONF_PING_PONG_ENABLE, default=False): cv.boolean,
            cv.Optional(
                CONF_PING_PONG_RECYCLE_TIME, default="600s"
            ): cv.positive_time_period_seconds,
            cv.Optional(CONF_SENSORS): cv.ensure_list(sensor_validation(Sensor)),
            cv.Optional(CONF_BINARY_SENSORS): cv.ensure_list(
                sensor_validation(BinarySensor)
            ),
            cv.Optional(CONF_PROVIDERS, default=[]): cv.ensure_list(PROVIDER_SCHEMA),
        },
    )
    .extend(ENCRYPTION_SCHEMA)
    .add_extra(validate_)
)


def transport_schema(cls: MockObjClass) -> cv.Schema:
    return TRANSPORT_SCHEMA.extend({cv.GenerateID(): cv.declare_id(cls)})


@dataclass
class PacketTransportData:
    # Remote sensor configs of every transport, keyed by CONF_SENSORS or CONF_BINARY_SENSORS.
    remote_sensors: dict[str, list[ConfigType]] = field(
        default_factory=lambda: {CONF_SENSORS: [], CONF_BINARY_SENSORS: []}
    )


_get_data = core_data_accessor(DOMAIN, PacketTransportData)


def _remote_sensors(kind: str, transport_id: ID) -> list[ConfigType]:
    """Return the remote sensors of one kind (CONF_SENSORS or CONF_BINARY_SENSORS) for a transport."""
    return [
        sensor
        for sensor in _get_data().remote_sensors[kind]
        if sensor[CONF_TRANSPORT_ID] == transport_id
    ]


def get_sensors(transport_id: ID) -> list[ConfigType]:
    """Return the list of sensors for this platform."""
    return [
        *_remote_sensors(CONF_SENSORS, transport_id),
        *_remote_sensors(CONF_BINARY_SENSORS, transport_id),
    ]


def _validate_packet_transport_sensor(
    kind: str,
) -> Callable[[ConfigType], ConfigType]:
    def validator(config: ConfigType) -> ConfigType:
        if CONF_NAME in config and CONF_INTERNAL not in config:
            raise cv.Invalid("Must provide internal: config when using name:")
        _get_data().remote_sensors[kind].append(config)
        return config

    return validator


validate_packet_transport_sensor = _validate_packet_transport_sensor(CONF_SENSORS)


def packet_transport_sensor_schema(
    base_schema: cv.Schema, kind: str = CONF_SENSORS
) -> cv.Schema:
    return cv.All(
        base_schema.extend(
            {
                cv.GenerateID(CONF_TRANSPORT_ID): cv.use_id(PacketTransport),
                cv.Optional(CONF_REMOTE_ID): cv.string_strict,
                cv.Required(CONF_PROVIDER): provider_name_validate,
            }
        ),
        cv.has_at_least_one_key(CONF_ID, CONF_REMOTE_ID),
        _validate_packet_transport_sensor(kind),
    )


def encryption_key_array(owner: ID, suffix: str, config: ConfigType) -> MockObj:
    """Emit the hashed key as 8 little endian words in flash and return the array.

    xxtea only reads it as aligned words, which ESP8266 can load from flash directly.
    """
    words = struct.unpack("<8I", hashlib.sha256(config[CONF_KEY].encode()).digest())
    key_id = cg.unique_global_id(f"{owner.id}_{suffix}_key", cg.uint32)
    return cg.progmem_array(key_id, cg.ArrayInitializer(*words))


async def register_packet_transport(var: MockObj, config: ConfigType) -> set[str]:
    var = await cg.register_component(var, config)
    cg.add(var.set_rolling_code_enable(config[CONF_ROLLING_CODE_ENABLE]))
    cg.add(var.set_ping_pong_enable(config[CONF_PING_PONG_ENABLE]))
    cg.add(
        var.set_ping_pong_recycle_time(
            config[CONF_PING_PONG_RECYCLE_TIME].total_seconds
        )
    )
    # Get directly configured providers, plus those from sensors and binary sensors
    transport_id = config[CONF_ID]
    providers = {sensor[CONF_PROVIDER] for sensor in get_sensors(transport_id)}.union(
        x[CONF_NAME] for x in config[CONF_PROVIDERS]
    )
    if providers:
        storage = cg.static_storage(
            transport_id, packet_transport_ns.struct("Provider"), len(providers)
        )
        cg.add(var.set_provider_storage(storage))
    for provider in sorted(providers):
        cg.add(var.add_provider(provider))
    for index, provider in enumerate(config[CONF_PROVIDERS]):
        if encryption := provider.get(CONF_ENCRYPTION):
            key = encryption_key_array(transport_id, f"provider{index}", encryption)
            cg.add(var.set_provider_encryption(provider[CONF_NAME], key))
    for kind, setter, type_ in (
        (CONF_SENSORS, var.set_remote_sensor_storage, Sensor),
        (CONF_BINARY_SENSORS, var.set_remote_binary_sensor_storage, BinarySensor),
    ):
        if remote := _remote_sensors(kind, transport_id):
            storage = cg.static_storage(
                transport_id,
                packet_transport_ns.struct("RemoteEntity").template(type_),
                len(remote),
            )
            cg.add(setter(storage))

    is_provider = False
    sensors = config.get(CONF_SENSORS, ())
    binary_sensors = config.get(CONF_BINARY_SENSORS, ())
    if sensors:
        storage = cg.static_storage(
            transport_id, packet_transport_ns.struct("Sensor"), len(sensors)
        )
        cg.add(var.set_sensor_storage(storage))
    if binary_sensors:
        storage = cg.static_storage(
            transport_id,
            packet_transport_ns.struct("BinarySensor"),
            len(binary_sensors),
        )
        cg.add(var.set_binary_sensor_storage(storage))
    for sens_conf in sensors:
        is_provider = True
        sens_id = sens_conf[CONF_ID]
        sensor = await cg.get_variable(sens_id)
        bcst_id = sens_conf.get(CONF_BROADCAST_ID, sens_id.id)
        cg.add(var.add_sensor(bcst_id, sensor))
    for sens_conf in binary_sensors:
        is_provider = True
        sens_id = sens_conf[CONF_ID]
        sensor = await cg.get_variable(sens_id)
        bcst_id = sens_conf.get(CONF_BROADCAST_ID, sens_id.id)
        cg.add(var.add_binary_sensor(bcst_id, sensor))

    if is_provider:
        cg.add(var.set_is_provider(True))
    if encryption := config.get(CONF_ENCRYPTION):
        cg.add(
            var.set_encryption_key(
                encryption_key_array(transport_id, "own", encryption)
            )
        )
    return providers


async def new_packet_transport(
    config: ConfigType, *args: Any
) -> tuple[MockObj, set[str]]:
    var = cg.new_Pvariable(config[CONF_ID], *args)
    cg.add(var.set_platform_name(config[CONF_PLATFORM]))
    providers = await register_packet_transport(var, config)
    return var, providers

from __future__ import annotations

from collections.abc import Callable, Coroutine
from dataclasses import dataclass, field
import logging
import math
from typing import Any, Literal, NamedTuple

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import uart
from esphome.components.const import CONF_ROLE
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_CONTINUOUS,
    CONF_FLOW_CONTROL_PIN,
    CONF_ID,
    CONF_UART_ID,
)
from esphome.core import ID, core_data_accessor
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.types import ConfigType, TemplateArgsType

from .helpers import PduBuffer

_LOGGER = logging.getLogger(__name__)

DEPENDENCIES = ["uart"]
DOMAIN = "modbus"
# Loading the hub makes the modbus_client.* actions available (they are registry entries only; no code is
# generated unless a config uses one).
AUTO_LOAD = ["modbus_base", "modbus_client"]

# Mirrors modbus_base::MAX_PDU_SIZE in modbus_base/modbus_definitions.h: 256-byte RTU frame minus address and CRC.
MAX_PDU_SIZE = 253
# Mirrors modbus_base::MAX_FRAME_SIZE: address, PDU and CRC.
MAX_FRAME_SIZE = MAX_PDU_SIZE + 3

# Mirror the per-function entity count limits from modbus_definitions.h. Keep these in step with the
# C++ constants of the same name; the spec sets a different ceiling for each function code.
MAX_NUM_OF_COILS_TO_READ = 2000
MAX_NUM_OF_DISCRETE_INPUTS_TO_READ = 2000
MAX_NUM_OF_COILS_TO_WRITE = 1968
MAX_NUM_OF_REGISTERS_TO_READ = 125
MAX_NUM_OF_REGISTERS_TO_WRITE = 123
MAX_NUM_OF_REGISTERS_TO_WRITE_RW = 121

modbus_ns = cg.esphome_ns.namespace("modbus")
Modbus = modbus_ns.class_("Modbus", cg.Component, uart.UARTDevice)
ModbusServer = modbus_ns.class_("ModbusServerHub", Modbus)
ModbusClient = modbus_ns.class_("ModbusClientHub", Modbus)
ModbusDevice = modbus_ns.class_("ModbusDevice")
ModbusClientDevice = modbus_ns.class_("ModbusClientDevice")
ModbusServerDevice = modbus_ns.class_("ModbusServerDevice")
CommandOptions = modbus_ns.struct("CommandOptions")
MULTI_CONF = True

CONF_ALLOW_BROADCAST_READ = "allow_broadcast_read"
CONF_EXPECT_BROADCAST_WRITE_RESPONSE = "expect_broadcast_write_response"
CONF_MODBUS_ID = "modbus_id"
CONF_PDU = "pdu"
CONF_SEND_WAIT_TIME = "send_wait_time"
CONF_TURNAROUND_TIME = "turnaround_time"

MODBUS_ROLES = ["client", "server"]


@dataclass
class ModbusData:
    send_response: bool = False
    # Hub id -> addresses of the server devices on it, recorded by final_validate_modbus_device().
    server_addresses: dict[str, set[int]] = field(default_factory=dict)


_get_data = core_data_accessor(DOMAIN, ModbusData)


def _hubs_on_uart(full: ConfigType, uart_id: str) -> list[ConfigType]:
    return [hub for hub in full.get(DOMAIN) or [] if str(hub[CONF_UART_ID]) == uart_id]


def hub_roles(full: ConfigType, uart_id: str) -> list[str]:
    """Roles of the modbus hubs on this UART."""
    return [hub[CONF_ROLE] for hub in _hubs_on_uart(full, uart_id)]


def server_addresses(full: ConfigType, uart_id: str) -> list[int]:
    """Sorted addresses of the server devices on the hubs on this UART; for to_code, after final validation."""
    data = _get_data().server_addresses
    return sorted(
        {
            address
            for hub in _hubs_on_uart(full, uart_id)
            for address in data.get(str(hub[CONF_ID]), ())
        }
    )


def longest_client_wait_ms(full: ConfigType, skip_uart_ids: set[str]) -> int:
    """turnaround_time plus send_wait_time of the slowest client hub not on skip_uart_ids, 0 without one."""
    return max(
        (
            hub[CONF_TURNAROUND_TIME].total_milliseconds
            + hub[CONF_SEND_WAIT_TIME].total_milliseconds
            for hub in full.get(DOMAIN) or []
            if hub[CONF_ROLE] == "client"
            and str(hub[CONF_UART_ID]) not in skip_uart_ids
        ),
        default=0,
    )


def longest_frame_time_ms(full: ConfigType, uart_id: ID) -> int:
    """Time the longest frame of a hub on uart_id takes on its line, 0 without a hub or a baud rate; for to_code.

    The hub sends its next frame only after that time, waited out after the write or by its flush with a
    flow_control_pin.
    """
    if not _hubs_on_uart(full, str(uart_id)):
        return 0
    return math.ceil(uart.wire_time_ms(uart_id, MAX_FRAME_SIZE) or 0)


# The client hub takes these times as 16-bit milliseconds; a Modbus timeout is far shorter anyway.
_HUB_TIME_PERIOD = cv.uint16_milliseconds()


# The write (mutating) function codes, matching modbus::helpers::is_function_code_write(). 0x17
# (read/write multiple) is included: it mutates, so the hub treats it as a write despite its read half.
_WRITE_FUNCTION_CODES = frozenset({0x05, 0x06, 0x0F, 0x10, 0x16, 0x17})

# Codes the hub refuses at address 0; keep in sync with modbus::helpers::is_function_code_broadcastable().
_NON_BROADCASTABLE_FUNCTION_CODES = frozenset(
    {0x01, 0x02, 0x03, 0x04, 0x14, 0x15, 0x17, 0x18}
)


def is_function_code_write(function_code: int) -> bool:
    """True if the Modbus function code writes (mutates). The exception bit (0x80) is masked off first,
    so an exception-flagged code still classifies by its base code (the runtime hub never queues one:
    queue_pdu() refuses them). Keep in sync with modbus::helpers::is_function_code_write()."""
    return function_code & 0x7F in _WRITE_FUNCTION_CODES


def is_function_code_broadcastable(function_code: int) -> bool:
    """True if the hub accepts the function code at address 0 without allow_broadcast_read."""
    return function_code & 0x7F not in _NON_BROADCASTABLE_FUNCTION_CODES


class _CommandOption(NamedTuple):
    """One per-command option forwarded to the hub (modbus::CommandOptions)."""

    conf_key: str
    field: str  # the C++ field, and so the set_<field>() setter name
    validator: Any  # the static (non-templatable) validator for the key
    cpp_type: Any  # the C++ type the value is generated as
    default: Any
    # Function codes the hub honours the option on; it is stripped from any other.
    applies_to: Callable[[int], bool]
    requires_broadcast_address: bool = False


def _not_write(function_code: int) -> bool:
    return not is_function_code_write(function_code)


def _not_broadcastable(function_code: int) -> bool:
    return not is_function_code_broadcastable(function_code)


# Per-direction command options, single-sourced so the schema, setters and applicability rule cannot
# drift; the C++ side adds the matching field per the rules on CommandOptions (modbus.h).
_COMMAND_OPTIONS: dict[str, list[_CommandOption]] = {
    "read": [
        _CommandOption(
            CONF_CONTINUOUS, "continuous", cv.boolean, bool, False, _not_write
        ),
        _CommandOption(
            CONF_ALLOW_BROADCAST_READ,
            "allow_broadcast_read",
            cv.boolean,
            bool,
            False,
            _not_broadcastable,
            requires_broadcast_address=True,
        ),
    ],
    "write": [
        _CommandOption(
            CONF_EXPECT_BROADCAST_WRITE_RESPONSE,
            "expect_broadcast_write_response",
            cv.boolean,
            bool,
            False,
            is_function_code_broadcastable,
            requires_broadcast_address=True,
        ),
    ],
}


def _command_options(direction: str) -> list[_CommandOption]:
    try:
        return _COMMAND_OPTIONS[direction]
    except KeyError:
        raise ValueError(f"unknown command-options direction {direction!r}") from None


def broadcast_only_option_keys() -> list[str]:
    return [
        option.conf_key
        for options in _COMMAND_OPTIONS.values()
        for option in options
        if option.requires_broadcast_address
    ]


def reject_broadcast_options_for_unicast(
    address_key: str,
) -> Callable[[ConfigType], ConfigType]:
    """Reject a broadcast-only option set true on a literal address other than 0."""

    def validator(config: ConfigType) -> ConfigType:
        address = config.get(address_key)
        if not isinstance(address, int) or address == BROADCAST_ADDRESS:
            return config
        for key in broadcast_only_option_keys():
            if config.get(key) is True:
                raise cv.Invalid(
                    f"'{key}' only applies to the broadcast address; set '{address_key}: 0' or "
                    f"remove the option.",
                    path=[key],
                )
        return config

    return validator


# Raw PDU; valid only during the automation.
PDU_SPAN = cg.byte_span

_request_on_request_slot = cg.slot_counter("MODBUS_ON_REQUEST_COUNT")


async def register_on_request_automation(hub: MockObj, config: ConfigType) -> None:
    """Run an automation for every request the hub reads (server) or sends (client)."""
    _request_on_request_slot(str(hub))
    await automation.build_callback_automation(
        hub,
        "add_on_request_callback",
        [(cg.uint8, "address"), (PDU_SPAN, "request")],
        config,
    )


_request_on_response_slot = cg.slot_counter("MODBUS_ON_RESPONSE_COUNT")


async def register_on_response_automation(hub: MockObj, config: ConfigType) -> None:
    """Run an automation for every response the hub gets (client), or sends or sees from another device (server)."""
    _request_on_response_slot(str(hub))
    await automation.build_callback_automation(
        hub,
        "add_on_response_callback",
        [(cg.uint8, "address"), (PDU_SPAN, "request"), (PDU_SPAN, "response")],
        config,
    )


def reject_inapplicable_command_options(
    pdu_key: str,
) -> Callable[[ConfigType], ConfigType]:
    """Reject an option set true that the hub would strip from a literal PDU's function code."""

    def validator(config: ConfigType) -> ConfigType:
        pdu = config[pdu_key]
        if not isinstance(pdu, list):
            return config
        for direction in _COMMAND_OPTIONS:
            for option in _command_options(direction):
                if config.get(option.conf_key) is True and not option.applies_to(
                    pdu[0]
                ):
                    raise cv.Invalid(
                        f"'{option.conf_key}: true' does not apply to function code "
                        f"0x{pdu[0]:02X}",
                        path=[option.conf_key],
                    )
        return config

    return validator


def command_options_schema(
    *,
    direction: Literal["read", "write"],
    templatable: bool = False,
    function_code: int | None = None,
) -> dict[cv.Optional, Any]:
    """Schema fragment for the per-command options of one direction; `function_code` (a typed
    action's fixed code) leaves out the options that do not apply to it.
    """
    return {
        cv.Optional(option.conf_key, default=option.default): (
            cv.templatable(option.validator) if templatable else option.validator
        )
        for option in _command_options(direction)
        if function_code is None or option.applies_to(function_code)
    }


def command_options_expression(
    config: ConfigType, *, direction: Literal["read", "write"]
) -> cg.StructInitializer:
    """Build the modbus::CommandOptions initializer for a config validated with
    command_options_schema() of the same direction. For static (non-templatable) options only;
    actions with lambda values use register_templatable_command_options() instead.
    """
    return cg.StructInitializer(
        CommandOptions,
        *(
            # Construct the value as its declared cpp_type, so a future non-bool option (enum,
            # uint16_t, ...) is emitted with the right type instead of whatever safe_exp() infers.
            (option.field, option.cpp_type(config[option.conf_key]))
            for option in _command_options(direction)
            if option.conf_key in config
        ),
    )


def add_command_options(
    var: MockObj,
    setter: str,
    config: ConfigType,
    *,
    direction: Literal["read", "write"],
) -> None:
    """Emit `var.<setter>(<options>)` for a config validated with command_options_schema() of the
    same direction, skipped when every option is at its C++ default."""
    if all(
        config.get(option.conf_key, option.default) == option.default
        for option in _command_options(direction)
    ):
        return
    cg.add(
        getattr(var, setter)(command_options_expression(config, direction=direction))
    )


async def register_templatable_command_options(
    var: MockObj, config: ConfigType, args: TemplateArgsType, direction: str
) -> None:
    """Generate the set_<option>() calls for the given direction's command options present in config.
    Pass the same direction the action's command_options_schema() used, so the keys generated match
    the ones the schema offered - a write action never emits a read option's setter. Options the
    schema did not add are simply absent. The consumer's C++ class declares a matching
    TEMPLATABLE_VALUE per option (e.g. TEMPLATABLE_VALUE(bool, continuous)).
    """
    for option in _command_options(direction):
        if option.conf_key not in config:
            continue
        value = config[option.conf_key]
        # Skip codegen when the value is its C++ zero (TemplatableFn::value() returns T{} when
        # unset): behaviourally identical, and saves a thunk plus a setup() call per action.
        if cg.is_template(value) or value != type(value)():
            cg.add(
                getattr(var, f"set_{option.field}")(
                    await cg.templatable(value, args, option.cpp_type)
                )
            )


CONFIG_SCHEMA = cv.typed_schema(
    {
        "client": cv.Schema(
            {
                cv.GenerateID(): cv.declare_id(ModbusClient),
                cv.Optional(CONF_FLOW_CONTROL_PIN): pins.gpio_output_pin_schema,
                cv.Optional(CONF_SEND_WAIT_TIME, default="2000ms"): _HUB_TIME_PERIOD,
                cv.Optional(CONF_TURNAROUND_TIME, default="600ms"): _HUB_TIME_PERIOD,
            }
        )
        .extend(cv.COMPONENT_SCHEMA)
        .extend(uart.UART_DEVICE_SCHEMA),
        "server": cv.Schema(
            {
                cv.GenerateID(): cv.declare_id(ModbusServer),
                cv.Optional(CONF_FLOW_CONTROL_PIN): pins.gpio_output_pin_schema,
            }
        )
        .extend(cv.COMPONENT_SCHEMA)
        .extend(uart.UART_DEVICE_SCHEMA),
    },
    key=CONF_ROLE,
    default_type="client",
)


async def to_code(config: ConfigType) -> None:
    cg.add_global(modbus_ns.using)
    var = await uart.new_uart_component(config)

    await cg.add_pin(var.set_flow_control_pin, config.get(CONF_FLOW_CONTROL_PIN))

    if _get_data().send_response:
        cg.add_define("USE_MODBUS_SEND_RESPONSE")

    if config[CONF_ROLE] == "client":
        cg.add(var.set_send_wait_time(config[CONF_SEND_WAIT_TIME]))
        cg.add(var.set_turnaround_time(config[CONF_TURNAROUND_TIME]))


# The broadcast address (0) is delivered to every device and is never answered (Modbus 4.1),
# so it cannot identify an individual device or read anything back.
BROADCAST_ADDRESS = 0


def reject_broadcast_address(
    address: int, usage: str, guidance: str, path: list[str] | None = None
) -> None:
    """Raise cv.Invalid if `address` is the Modbus broadcast address (0).

    `usage` names how the address is being used (e.g. "a server device address") and `guidance`
    is a sentence telling the user what to do instead. Sharing the leading sentence here keeps the
    call sites (server device, modbus_controller) from drifting apart.
    """
    if address == BROADCAST_ADDRESS:
        raise cv.Invalid(
            f"Address 0 is the Modbus broadcast address and cannot be used as {usage}. {guidance}",
            path,
        )


def _validate_server_address(value: Any) -> int:
    address = cv.hex_uint8_t(value)
    reject_broadcast_address(
        address,
        "a server device address",
        "Assign a unique unit address instead.",
    )
    return address


def _validate_response_address(value: Any) -> int:
    address = cv.hex_uint8_t(value)
    reject_broadcast_address(
        address,
        "the address of a response",
        "A broadcast is never answered.",
    )
    return address


def modbus_device_schema(
    default_address: int | None, role: Literal["client", "server"] = "client"
) -> cv.Schema:
    hub_type = ModbusClient if role == "client" else ModbusServer
    address_validator = _validate_server_address if role == "server" else cv.hex_uint8_t
    schema = {
        cv.GenerateID(CONF_MODBUS_ID): cv.use_id(hub_type),
    }
    if default_address is None:
        schema[cv.Required(CONF_ADDRESS)] = address_validator
    else:
        schema[cv.Optional(CONF_ADDRESS, default=default_address)] = address_validator
    return cv.Schema(schema)


def final_validate_modbus_device(
    name: str, *, role: Literal["server", "client"] | None = None
) -> Callable[[ConfigType], ConfigType]:
    def validate_role(value: str) -> str:
        assert role in MODBUS_ROLES
        if value != role:
            raise cv.Invalid(f"Component {name} requires role to be {role}")
        return value

    def validate_hub(hub_config: ConfigType) -> ConfigType:
        hub_schema = {}
        if role is not None:
            hub_schema[cv.Required(CONF_ROLE)] = validate_role

        return cv.Schema(hub_schema, extra=cv.ALLOW_EXTRA)(hub_config)

    schema = cv.Schema(
        {cv.Required(CONF_MODBUS_ID): fv.id_declaration_match_schema(validate_hub)},
        extra=cv.ALLOW_EXTRA,
    )
    if role != "server":
        return schema

    def validate(config: ConfigType) -> ConfigType:
        hub_id = str(config[CONF_MODBUS_ID])
        config = schema(config)
        _get_data().server_addresses.setdefault(hub_id, set()).add(config[CONF_ADDRESS])
        return config

    return validate


async def register_modbus_client_device(var: MockObj, config: ConfigType) -> None:
    await cg.register_parented(var, config[CONF_MODBUS_ID])
    cg.add(var.set_address(config[CONF_ADDRESS]))


def new_modbus_client_component(
    config: ConfigType, *args: Any
) -> Coroutine[Any, Any, MockObj]:
    """Construct, register and attach to the modbus bus; args go to the constructor."""
    return cg.new_bus_component(register_modbus_client_device, config, *args)


async def register_modbus_server_device(var: MockObj, config: ConfigType) -> None:
    parent = await cg.get_variable(config[CONF_MODBUS_ID])
    cg.add(var.set_address(config[CONF_ADDRESS]))
    cg.add(parent.register_device(var))


async def register_modbus_device(var: MockObj, config: ConfigType) -> None:
    # Remove before 2026.12.0
    _LOGGER.warning(
        "'register_modbus_device' is deprecated, use 'register_modbus_client_device' "
        "instead. Will be removed in 2026.12.0"
    )
    return await register_modbus_client_device(var, config)


def _enable_send_response(config: ConfigType) -> ConfigType:
    # send_response() only exists with the define; to_code emits it from this fact.
    _get_data().send_response = True
    return config


def _pdu_literal(config: ConfigType, value: list[int]) -> str:
    return f"std::array<uint8_t, {len(value)}>{{{', '.join(str(b) for b in value)}}}"


automation.register_apply_action(
    "modbus.send_response",
    cv.Schema(
        {
            cv.GenerateID(CONF_MODBUS_ID): cv.use_id(ModbusServer),
            cv.Required(CONF_ADDRESS): cv.templatable(_validate_response_address),
            cv.Required(CONF_PDU): cv.templatable(
                cv.All(
                    cv.ensure_list(cv.hex_uint8_t),
                    cv.Length(min=1, max=MAX_PDU_SIZE),
                )
            ),
        }
    ).add_extra(_enable_send_response),
    automation.ApplyCall(
        "send_response({}, {})",
        (
            (CONF_ADDRESS, cg.uint8),
            (CONF_PDU, PduBuffer, _pdu_literal),
        ),
    ),
    id_key=CONF_MODBUS_ID,
)

from collections.abc import Callable
import dataclasses
from ipaddress import IPv4Address, IPv6Address
import logging
import math
import re
from typing import Any

from esphome import automation
import esphome.codegen as cg
from esphome.components.const import CONF_DESCRIPTION, CONF_HOST
from esphome.components.logger import request_log_listener
from esphome.components.network import require_ipv4, require_ipv6

# ENCRYPTION_SCHEMA and validate_encryption_key are re-exported for external
# components and downstream consumers that import them from api
from esphome.components.noise import (  # noqa: F401
    ENCRYPTION_SCHEMA,
    decode_encryption_key,
    enable_spare_ephemeral,
    encryption_schema,
    new_psk_progmem,
    validate_encryption_key,
)
from esphome.config_helpers import filter_source_files_from_defines, get_logger_level
import esphome.config_validation as cv
from esphome.const import (
    CONF_ACTION,
    CONF_ACTIONS,
    CONF_CAPTURE_RESPONSE,
    CONF_DATA,
    CONF_DATA_TEMPLATE,
    CONF_DEFAULT,
    CONF_DELAY,
    CONF_ENCRYPTION,
    CONF_EVENT,
    CONF_ID,
    CONF_KEEPALIVE,
    CONF_KEY,
    CONF_MAX_CONNECTIONS,
    CONF_ON_CLIENT_CONNECTED,
    CONF_ON_CLIENT_DISCONNECTED,
    CONF_ON_ERROR,
    CONF_ON_SUCCESS,
    CONF_PASSWORD,
    CONF_PORT,
    CONF_REBOOT_TIMEOUT,
    CONF_RESPONSE_TEMPLATE,
    CONF_SERVICE,
    CONF_SERVICES,
    CONF_TAG,
    CONF_THEN,
    CONF_TRIGGER_ID,
    CONF_TYPE,
    CONF_VARIABLES,
)
from esphome.core import (
    CORE,
    ID,
    CoroPriority,
    EsphomeError,
    Lambda,
    core_data_accessor,
    coroutine_with_priority,
)
from esphome.core.config import suspend_loop_enabled
from esphome.cpp_generator import (
    Expression,
    LambdaExpression,
    MockObj,
    TemplateArgsType,
)
from esphome.helpers import fnv1_hash
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigFragmentType, ConfigType

from . import wizard
from .wizard import WizardData

# Compat alias: downstream consumers (e.g. device-builder) referenced the
# schema by its old private name before it moved to the noise component
_encryption_schema = encryption_schema

_LOGGER = logging.getLogger(__name__)

DOMAIN = "api"
DEPENDENCIES = ["network"]
CODEOWNERS = ["@esphome/core"]


def encryption_configured() -> bool:
    """True when the api has an encryption block, with a key in YAML or provisioned at run time."""
    return CONF_ENCRYPTION in (CORE.config.get(DOMAIN) or {})


@dataclasses.dataclass
class APIData:
    """Codegen state of the api component, kept in CORE.data."""

    needs_json: bool = False
    wizard: WizardData = dataclasses.field(default_factory=WizardData)


_get_data = core_data_accessor(DOMAIN, APIData)


def AUTO_LOAD(config: ConfigType) -> list[str]:
    """Conditionally auto-load noise (encryption) and json (capture_response)."""
    base = ["socket"]

    # A falsy config is a tooling probe for the maximal set (None from
    # dependency resolution, {} from the components-graph platform probe);
    # a validated config always carries defaults, never empty
    if not config or CONF_ENCRYPTION in config:
        base = base + ["noise"]

    # Set during validation by capture_response: true or api.respond data
    if not config or _get_data().needs_json:
        return base + ["json"]

    return base


api_ns = cg.esphome_ns.namespace("api")
APIServer = api_ns.class_("APIServer", cg.Component)
# The homeassistant component adds an item to both for each imported entity
SUBSCRIBE_HOMEASSISTANT_IMPORTS = cg.HubFunction(
    "subscribe_homeassistant_imports",
    cg.void,
    [],
    define="USE_API_HOMEASSISTANT_IMPORTS",
    direct=api_ns.subscribe_homeassistant_imports,
)
DUMP_HOMEASSISTANT_IMPORTS = cg.HubFunction(
    "dump_homeassistant_imports",
    cg.void,
    [],
    define="USE_API_HOMEASSISTANT_IMPORTS",
    direct=api_ns.dump_homeassistant_imports,
)
HomeAssistantServiceCallAction = api_ns.class_(
    "HomeAssistantServiceCallAction", automation.Action
)
HomeAssistantField = api_ns.struct("HomeAssistantField")
ActionResponse = api_ns.class_("ActionResponse")
HomeAssistantActionResponseTrigger = api_ns.class_(
    "HomeAssistantActionResponseTrigger", automation.Trigger
)
UserServiceCallback = api_ns.class_("UserServiceCallback")
ListEntitiesServicesArgument = api_ns.class_("ListEntitiesServicesArgument")
# Owning element type for each YAML service variable type.  Used to derive both
# the zero-copy native types and the owning fallback types below.
_SERVICE_ARG_SCALAR_TYPES: dict[str, MockObj] = {
    "bool": cg.bool_,
    "int": cg.int32,
    "float": cg.float_,
    "string": cg.std_string,
}
SERVICE_ARG_NATIVE_TYPES: dict[str, MockObj] = {
    # Scalars are passed by value; string uses a non-owning view into rx_buf_.
    **_SERVICE_ARG_SCALAR_TYPES,
    "string": cg.StringRef,
    # Arrays are passed as non-owning const references into rx_buf_.
    **{
        f"{name}[]": cg.FixedVector.template(t).operator("const").operator("ref")
        for name, t in _SERVICE_ARG_SCALAR_TYPES.items()
    },
}
# Owning fallback types used when the action chain contains non-synchronous actions
# (delay, wait_until, script.wait, etc.).  The default non-owning types reference
# storage in the receive buffer, which is reused once the synchronous portion of
# the chain returns.  FixedVector is also non-copyable, so the deferred lambda
# capture in DelayAction::play_complex would fail to compile.
SERVICE_ARG_FALLBACK_TYPES: dict[str, MockObj] = {
    "string": cg.std_string,
    **{
        f"{name}[]": cg.std_vector.template(t)
        for name, t in _SERVICE_ARG_SCALAR_TYPES.items()
    },
}
CONF_BATCH_DELAY = "batch_delay"
CONF_CUSTOM_SERVICES = "custom_services"
CONF_EXAMPLE = "example"
CONF_REQUIRED = "required"
CONF_HOMEASSISTANT_SERVICES = "homeassistant_services"
CONF_HOMEASSISTANT_STATES = "homeassistant_states"
CONF_LISTEN_BACKLOG = "listen_backlog"
CONF_MAX_SEND_QUEUE = "max_send_queue"
CONF_ON_CLIENT_SYNCED = "on_client_synced"
CONF_OUTGOING_CONNECTION = "outgoing_connection"
CONF_STATE_SUBSCRIPTION_ONLY = "state_subscription_only"

# Schema defaults that also match the C++ initializers in api_server.h; codegen
# skips the setter when the config equals them.
DEFAULT_PORT = 6053
DEFAULT_REBOOT_TIMEOUT = "15min"
DEFAULT_BATCH_DELAY = "100ms"
DEFAULT_LISTEN_BACKLOG = 4
DEFAULT_KEEPALIVE = "60s"


def _register_provisioning_source(config: ConfigType) -> ConfigType:
    """Register the API as a provisioning source when encryption is enabled.

    With no ``key`` the device boots unprovisioned and is set up on first
    connection; a YAML ``key`` means it is born provisioned. Either way the API
    drives the provisioning manager, so it counts as a source for `provisioning:`.
    A hardcoded ``key`` is reported so `provisioning:` can warn about it.
    """
    if (encryption := config.get(CONF_ENCRYPTION)) is not None:
        from esphome.components import provisioning

        provisioning.register_source("api")
        if CONF_KEY in encryption:
            provisioning.report_hardcoded_credentials("api")
    return config


CONF_SUPPORTS_RESPONSE = "supports_response"

SupportsResponseType = api_ns.namespace("enums").enum("SupportsResponseType")
SUPPORTS_RESPONSE_OPTIONS = SupportsResponseType.options(
    "none", "optional", "only", "status", prefix="SUPPORTS_RESPONSE_"
)


def _auto_detect_supports_response(config: ConfigType) -> ConfigType:
    """Auto-detect supports_response based on api.respond usage in the action's then block.

    - If api.respond with data found: set to "optional" (unless user explicitly set)
    - If api.respond without data found: set to "status" (unless user explicitly set)
    - If no api.respond found: set to "none" (unless user explicitly set)
    """

    def scan_actions(items: ConfigFragmentType) -> tuple[bool, bool]:
        """Recursively scan actions for api.respond.

        Returns: (found, has_data) tuple - has_data is True if ANY api.respond has data
        """
        found_any = False
        has_data_any = False

        if isinstance(items, list):
            for item in items:
                found, has_data = scan_actions(item)
                if found:
                    found_any = True
                    has_data_any = has_data_any or has_data
        elif isinstance(items, dict):
            # Check if this is an api.respond action
            if "api.respond" in items:
                respond_config = items["api.respond"]
                has_data = isinstance(respond_config, dict) and "data" in respond_config
                return True, has_data
            # Recursively check all values
            for value in items.values():
                found, has_data = scan_actions(value)
                if found:
                    found_any = True
                    has_data_any = has_data_any or has_data

        return found_any, has_data_any

    then = config.get(CONF_THEN, [])
    action_name = config.get(CONF_ACTION)
    found, has_data = scan_actions(then)

    # If user explicitly set supports_response, validate and use that
    if CONF_SUPPORTS_RESPONSE in config:
        user_value = config[CONF_SUPPORTS_RESPONSE]
        # Validate: "only" requires api.respond with data
        if user_value == "only" and not has_data:
            raise cv.Invalid(
                f"Action '{action_name}' has supports_response=only but no api.respond "
                "action with 'data:' was found. Use 'status' for responses without data, "
                "or add 'data:' to your api.respond action."
            )
        return config

    # Auto-detect based on api.respond usage
    if found:
        config[CONF_SUPPORTS_RESPONSE] = "optional" if has_data else "status"
    else:
        config[CONF_SUPPORTS_RESPONSE] = "none"

    return config


def _validate_supports_response(value: Any) -> str:
    """Validate supports_response after auto-detection has set the value."""
    return cv.enum(SUPPORTS_RESPONSE_OPTIONS, lower=True)(value)


def _not_boolean(value: Any) -> Any:
    # bool is an int subclass, and "true" cannot be parsed as a number by the client
    if isinstance(value, bool):
        raise cv.Invalid("Expected a number, got a boolean")
    return value


def _finite(value: float) -> float:
    if not math.isfinite(value):
        raise cv.Invalid("Expected a finite number")
    return value


def _no_nul(value: str) -> str:
    # The default is a C string in flash, so a NUL would cut it short
    if "\0" in value:
        raise cv.Invalid("A default cannot contain a NUL character")
    return value


# The wire carries the default as text; the client parses it into ExecuteServiceArgument's
# types, so the values are kept within what int32 and float hold
FLOAT32_MAX = 3.4028235e38
_DEFAULT_VALUE_VALIDATORS: dict[str, Callable[[Any], Any]] = {
    "bool": cv.boolean,
    "int": cv.All(_not_boolean, cv.int_range(min=-(2**31), max=2**31 - 1)),
    "float": cv.All(
        _not_boolean,
        cv.float_,
        _finite,
        cv.float_range(min=-FLOAT32_MAX, max=FLOAT32_MAX),
    ),
    "string": cv.All(cv.string_strict, _no_nul),
}
assert _DEFAULT_VALUE_VALIDATORS.keys() == _SERVICE_ARG_SCALAR_TYPES.keys()


def _validate_variable_optionality(value: ConfigType) -> ConfigType:
    """Cross-validate required/default against the variable type."""
    var_type = value[CONF_TYPE]
    if _is_optional_var(value) and var_type not in _DEFAULT_VALUE_VALIDATORS:
        raise cv.Invalid("Array variables cannot be optional")
    if CONF_DEFAULT in value:
        if value.get(CONF_REQUIRED) is True:
            raise cv.Invalid("A variable with a default cannot set required: true")
        value[CONF_DEFAULT] = _DEFAULT_VALUE_VALIDATORS[var_type](value[CONF_DEFAULT])
    return value


VARIABLE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_TYPE): cv.one_of(*SERVICE_ARG_NATIVE_TYPES, lower=True),
            cv.Optional(CONF_DESCRIPTION): cv.string_strict,
            cv.Optional(CONF_EXAMPLE): cv.string_strict,
            cv.Optional(CONF_REQUIRED): cv.boolean,
            cv.Optional(CONF_DEFAULT): cv.valid,
        }
    ),
    _validate_variable_optionality,
)

# Accepts the plain `name: type` shorthand or the full mapping form
validate_variable = cv.maybe_simple_value(VARIABLE_SCHEMA, key=CONF_TYPE)


def _validate_reserved_variables(config: ConfigType) -> ConfigType:
    """Reject variables named like the arguments a response service passes first."""
    mode = config[CONF_SUPPORTS_RESPONSE]
    reserved = {"none": (), "optional": ("call_id", "return_response")}
    for name in reserved.get(mode, ("call_id",)):
        if name in config[CONF_VARIABLES]:
            raise cv.Invalid(
                f"'{name}' is reserved with supports_response: {mode}, "
                "give the variable another name",
                path=[CONF_VARIABLES, name],
            )
    return config


ACTIONS_SCHEMA = automation.validate_automation(
    {
        cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(UserServiceCallback),
        cv.Exclusive(CONF_SERVICE, group_of_exclusion=CONF_ACTION): cv.valid_name,
        cv.Exclusive(CONF_ACTION, group_of_exclusion=CONF_ACTION): cv.valid_name,
        cv.Optional(CONF_DESCRIPTION): cv.string_strict,
        cv.Optional(CONF_VARIABLES, default={}): cv.Schema(
            {
                cv.validate_id_name: validate_variable,
            }
        ),
        # No default - auto-detected by _auto_detect_supports_response
        cv.Optional(CONF_SUPPORTS_RESPONSE): cv.enum(
            SUPPORTS_RESPONSE_OPTIONS, lower=True
        ),
    },
    cv.All(
        cv.has_exactly_one_key(CONF_SERVICE, CONF_ACTION),
        cv.rename_key(CONF_SERVICE, CONF_ACTION),
        _auto_detect_supports_response,
        # Re-validate supports_response after auto-detection sets it
        cv.Schema(
            {cv.Required(CONF_SUPPORTS_RESPONSE): _validate_supports_response},
            extra=cv.ALLOW_EXTRA,
        ),
        _validate_reserved_variables,
    ),
)


def _consume_api_sockets(config: ConfigType) -> ConfigType:
    """Register socket needs for API component."""
    from esphome.components import socket

    # API needs 1 listening socket + typically 3 concurrent client connections
    # (not max_connections, which is the upper limit rarely reached)
    socket.consume_sockets(3, "api")(config)
    socket.consume_sockets(1, "api", socket.SocketType.TCP_LISTEN)(config)
    if CONF_OUTGOING_CONNECTION in config:
        socket.consume_sockets(1, "api_outgoing_connection")(config)
    return config


def _validate_outgoing_connection(config: ConfigType) -> ConfigType:
    if (outgoing := config.get(CONF_OUTGOING_CONNECTION)) is None:
        return config
    # A device with no client reboots once reboot_timeout passes, so a delay that
    # reaches it would reboot the device before it ever dials
    reboot_timeout = config[CONF_REBOOT_TIMEOUT]
    delay = outgoing[CONF_DELAY]
    if reboot_timeout.total_milliseconds and delay >= reboot_timeout:
        raise cv.Invalid(
            f"delay must be shorter than reboot_timeout ({reboot_timeout}), "
            "otherwise the device reboots before it dials",
            path=[CONF_OUTGOING_CONNECTION, CONF_DELAY],
        )
    return config


def _validate_outgoing_host(value: str) -> IPv4Address | IPv6Address:
    """Only accept an address the device itself can parse.

    Python accepts a scope id, which neither `inet_pton` nor lwIP's `inet6_aton`
    takes, and a v4-mapped address is dialed as plain IPv4, needing no IPv6 build.
    """
    address = cv.ipaddress(value)
    if isinstance(address, IPv6Address):
        if address.scope_id is not None:
            raise cv.Invalid(
                f"{value} carries a scope id, which the device cannot parse; "
                "give the address without the '%' part"
            )
        if (mapped := address.ipv4_mapped) is not None:
            address = mapped
    # The build must carry the host's address family for the dial to work
    require = require_ipv6 if isinstance(address, IPv6Address) else require_ipv4
    require("api.outgoing_connection")(value)
    return address


_OUTGOING_CONNECTION_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_HOST): _validate_outgoing_host,
        cv.Optional(CONF_PORT, default=6054): cv.port,
        # Bounded against reboot_timeout in _validate_outgoing_connection
        cv.Optional(CONF_DELAY, default="60s"): cv.positive_time_period_milliseconds,
    }
)


@schema_extractor("schema")
def _outgoing_connection_schema(config: ConfigType | None) -> ConfigType:
    # A bare `outgoing_connection:` block is valid; without a host the device
    # dials the remembered last dial-back client
    if config is SCHEMA_EXTRACT:
        # Let the language-schema dumper walk host, port and delay
        return _OUTGOING_CONNECTION_SCHEMA
    if config is None:
        config = {}
    return _OUTGOING_CONNECTION_SCHEMA(config)


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(APIServer),
            cv.Optional(CONF_PORT, default=DEFAULT_PORT): cv.port,
            # Removed in 2026.1.0 - kept to provide helpful error message
            cv.Optional(CONF_PASSWORD): cv.invalid(
                "The 'password' option has been removed in ESPHome 2026.1.0.\n"
                "Password authentication was deprecated in May 2022.\n"
                "Please migrate to encryption for secure API communication:\n\n"
                "api:\n"
                "  encryption:\n"
                "    key: !secret api_encryption_key\n\n"
                "Generate a key with: openssl rand -base64 32\n"
                "Or visit https://esphome.io/components/api/#configuration-variables"
            ),
            cv.Optional(
                CONF_REBOOT_TIMEOUT, default=DEFAULT_REBOOT_TIMEOUT
            ): cv.positive_time_period_milliseconds,
            cv.Exclusive(
                CONF_SERVICES, group_of_exclusion=CONF_ACTIONS
            ): ACTIONS_SCHEMA,
            cv.Exclusive(CONF_ACTIONS, group_of_exclusion=CONF_ACTIONS): ACTIONS_SCHEMA,
            cv.Optional(CONF_ENCRYPTION): encryption_schema,
            cv.Optional(wizard.CONF_WIZARD): wizard.WIZARD_SCHEMA,
            cv.Optional(CONF_OUTGOING_CONNECTION): _outgoing_connection_schema,
            # Sent to the client in HelloResponse; raised for sleepy devices
            # Sent in whole seconds
            cv.Optional(
                CONF_KEEPALIVE, default=DEFAULT_KEEPALIVE
            ): cv.time_period_range(
                cv.positive_time_period_seconds, min="60s", max="1h"
            ),
            cv.Optional(
                CONF_BATCH_DELAY, default=DEFAULT_BATCH_DELAY
            ): cv.uint16_milliseconds(),
            cv.Optional(CONF_CUSTOM_SERVICES, default=False): cv.boolean,
            cv.Optional(CONF_HOMEASSISTANT_SERVICES, default=False): cv.boolean,
            cv.Optional(CONF_HOMEASSISTANT_STATES, default=False): cv.boolean,
            cv.Optional(CONF_ON_CLIENT_CONNECTED): automation.validate_automation(
                single=True
            ),
            cv.Optional(CONF_ON_CLIENT_DISCONNECTED): automation.validate_automation(
                single=True
            ),
            cv.Optional(CONF_ON_CLIENT_SYNCED): automation.validate_automation(
                single=True
            ),
            # Connection limits to prevent memory exhaustion on resource-constrained devices
            # Each connection uses ~500-1000 bytes of RAM plus system resources
            # Platform defaults based on available RAM and network stack implementation:
            cv.SplitDefault(
                CONF_LISTEN_BACKLOG,
                esp8266=1,  # Limited RAM (~40KB free), LWIP raw sockets
                esp32=4,  # More RAM (520KB), BSD sockets
                rp2=1,  # Limited RAM (264KB), LWIP raw sockets like ESP8266
                bk72xx=4,  # Moderate RAM, BSD-style sockets
                rtl87xx=4,  # Moderate RAM, BSD-style sockets
                host=4,  # Abundant resources
                ln882x=4,  # Moderate RAM
                nrf52=4,  # ~256KB RAM, BSD sockets
            ): cv.int_range(min=1, max=10),
            cv.SplitDefault(
                CONF_MAX_CONNECTIONS,
                esp8266=4,  # ~40KB free RAM, each connection uses ~500-1000 bytes
                esp32=5,  # 520KB RAM available
                rp2=4,  # 264KB RAM but LWIP constraints
                bk72xx=5,  # Moderate RAM
                rtl87xx=5,  # Moderate RAM
                host=8,  # Abundant resources
                ln882x=5,  # Moderate RAM
                nrf52=4,  # ~256KB RAM, BSD sockets, Thread (single HA controller)
            ): cv.int_range(min=1, max=20),
            # Max queued messages per connection, and 2 KB of backlog per slot up
            # to 64 KB (a lone message is exempt), before the connection is dropped
            # Platform defaults based on available RAM and typical message rates:
            cv.SplitDefault(
                CONF_MAX_SEND_QUEUE,
                esp8266=4,  # Limited RAM, need to fail fast
                esp32=8,  # More RAM, can buffer more
                rp2=8,  # Moderate RAM
                bk72xx=8,  # Moderate RAM
                nrf52=8,  # Moderate RAM
                rtl87xx=8,  # Moderate RAM
                host=16,  # Abundant resources
                ln882x=8,  # Moderate RAM
            ): cv.int_range(min=1, max=64),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.rename_key(CONF_SERVICES, CONF_ACTIONS),
    cv.key_requires(
        CONF_OUTGOING_CONNECTION,
        CONF_ENCRYPTION,
        hint="The peer is verified by its key",
    ),
    _validate_outgoing_connection,
    _consume_api_sockets,
    _register_provisioning_source,
)


def _has_action_metadata(actions: list[ConfigType]) -> bool:
    # Empty strings count as unset, matching _action_strings
    return any(
        conf.get(CONF_DESCRIPTION)
        or any(
            var_.get(CONF_DESCRIPTION) or var_.get(CONF_EXAMPLE)
            for var_ in conf[CONF_VARIABLES].values()
        )
        for conf in actions
    )


def _is_optional_var(var_: ConfigType) -> bool:
    return CONF_DEFAULT in var_ or var_.get(CONF_REQUIRED) is False


def _has_optional_args(actions: list[ConfigType]) -> bool:
    return any(
        _is_optional_var(var_)
        for conf in actions
        for var_ in conf[CONF_VARIABLES].values()
    )


def _default_to_wire(value: Any) -> str:
    """Serialize a validated default for the wire; clients coerce by arg type."""
    if isinstance(value, bool):
        return "true" if value else "false"
    return str(value)


def _action_strings(
    conf: ConfigType, has_metadata: bool, has_optional: bool
) -> list[str | None]:
    """Strings of one action in the table order UserServiceStatic (user_services.h) expects."""
    # An empty description or example is treated as unset
    strings: list[str | None] = [conf[CONF_ACTION]]
    if has_metadata:
        strings.append(conf.get(CONF_DESCRIPTION) or None)
    for name, var_ in conf[CONF_VARIABLES].items():
        strings.append(name)
        if has_metadata:
            strings += [
                var_.get(CONF_DESCRIPTION) or None,
                var_.get(CONF_EXAMPLE) or None,
            ]
        if has_optional:
            # The default slot doubles as the optional flag: nullptr for a required variable,
            # "" for an optional one without a default (an empty string default is the same)
            if not _is_optional_var(var_):
                strings.append(None)
            elif (default := var_.get(CONF_DEFAULT)) is None:
                strings.append("")
            else:
                strings.append(_default_to_wire(default))
    return strings


def _final_validate(config: ConfigType) -> None:
    wizard.final_validate(config)
    if CORE.is_esp32:
        from esphome.components import esp32, socket

        # The drain compiles in only with fast select and core locking (USE_API_PEER_CLOSE_DRAIN); it holds the
        # sockets of two clients that closed first until their ACKs arrive
        if socket.fast_select_enabled() and esp32.lwip_tcpip_core_locking_enabled():
            socket.consume_sockets(2, "api_peer_close_drain")(config)


FINAL_VALIDATE_SCHEMA = _final_validate


def _add_action_strings(index: int, strings: list[str | None]) -> MockObj:
    """Emit the PROGMEM string table for one action."""
    return cg.progmem_array(
        ID(f"api_action{index}_strings", is_declaration=True, type=cg.const_char_ptr),
        [cg.nullptr if s is None else cg.shared_progmem_string(s) for s in strings],
    )


def keep_loopback_clients() -> None:
    """Keep clients on the IPv4 loopback address (127.0.0.0/8) while the network is down; call from to_code."""
    cg.add_define("USE_API_LOOPBACK_CLIENTS")


@coroutine_with_priority(CoroPriority.WEB)
async def to_code(config: ConfigType) -> None:
    var = await cg.new_component(config)

    CORE.register_controller(var)

    # Request a log listener slot for API log streaming
    request_log_listener()

    # Skip the setters when the config matches the C++ initializers (DEFAULT_*).
    if (port := config[CONF_PORT]) != DEFAULT_PORT:
        cg.add(var.set_port(port))
    if (reboot_timeout := config[CONF_REBOOT_TIMEOUT]) != cv.time_period(
        DEFAULT_REBOOT_TIMEOUT
    ):
        cg.add(var.set_reboot_timeout(reboot_timeout))
    if (batch_delay := config[CONF_BATCH_DELAY]) != cv.time_period(DEFAULT_BATCH_DELAY):
        cg.add(var.set_batch_delay(batch_delay))
    if (
        listen_backlog := config.get(CONF_LISTEN_BACKLOG)
    ) is not None and listen_backlog != DEFAULT_LISTEN_BACKLOG:
        cg.add(var.set_listen_backlog(listen_backlog))
    cg.add_define("MAX_API_CONNECTIONS", config[CONF_MAX_CONNECTIONS])
    cg.add_define("API_MAX_SEND_QUEUE", config[CONF_MAX_SEND_QUEUE])
    keepalive = config[CONF_KEEPALIVE]
    cg.add_define("API_KEEPALIVE_TIMEOUT_MS", keepalive.total_milliseconds)
    if keepalive != cv.time_period(DEFAULT_KEEPALIVE):
        cg.add_define("USE_API_KEEPALIVE_INTERVAL")

    actions = config.get(CONF_ACTIONS, [])
    has_user_actions = bool(actions) or config[CONF_CUSTOM_SERVICES]
    # Set USE_API_USER_DEFINED_ACTIONS if any services are enabled
    if has_user_actions:
        cg.add_define("USE_API_USER_DEFINED_ACTIONS")

    # Set USE_API_CUSTOM_SERVICES if external components need dynamic service registration
    if config[CONF_CUSTOM_SERVICES]:
        cg.add_define("USE_API_CUSTOM_SERVICES")

    if config[CONF_HOMEASSISTANT_SERVICES]:
        cg.add_define("USE_API_HOMEASSISTANT_SERVICES")

    if config[CONF_HOMEASSISTANT_STATES]:
        cg.add_define("USE_API_HOMEASSISTANT_STATES")

    if actions:
        # Metadata is compiled in for every action once any action declares it, because the
        # string table layout is fixed by the define rather than per action
        has_metadata = _has_action_metadata(actions)
        if has_metadata:
            cg.add_define("USE_API_USER_DEFINED_ACTION_METADATA")
        has_optional = _has_optional_args(actions)
        if has_optional:
            cg.add_define("USE_API_USER_DEFINED_ACTION_OPTIONAL_ARGS")
        # Collect all services first, then register all at once with initializer_list
        services: list[cg.MockObj] = []
        for index, conf in enumerate(actions):
            func_args: list[tuple[MockObj, str]] = []
            service_template_args: list[MockObj] = []  # User service argument types

            # Determine supports_response mode
            # cv.enum returns the key with enum_value attribute containing the MockObj
            supports_response_key = conf[CONF_SUPPORTS_RESPONSE]
            supports_response = supports_response_key.enum_value
            is_none = supports_response_key == "none"
            is_optional = supports_response_key == "optional"

            # Add call_id and return_response based on supports_response mode
            # These must match the arguments UserServiceCallback passes
            # - none: no extra args
            # - status: call_id only (for reporting success/error without data)
            # - only: call_id only (response always expected with data)
            # - optional: call_id + return_response (client decides)
            if not is_none:
                # call_id is present for "optional", "only", and "status"
                func_args.append((cg.uint32, "call_id"))
                # return_response only present for "optional"
                if is_optional:
                    func_args.append((cg.bool_, "return_response"))

            # Check if action chain has non-synchronous actions that would make
            # non-owning args (StringRef, const FixedVector&) dangle once the
            # rx_buf_ is reused after a delay/wait_until/script.wait/etc.  The
            # FixedVector references would also fail to compile because they
            # are non-copyable and DelayAction captures args by value.
            has_non_synchronous = automation.has_non_synchronous_actions(
                conf.get(CONF_THEN, [])
            )

            for name, var_ in conf[CONF_VARIABLES].items():
                var_type = var_[CONF_TYPE]
                if has_non_synchronous and var_type in SERVICE_ARG_FALLBACK_TYPES:
                    native = SERVICE_ARG_FALLBACK_TYPES[var_type]
                else:
                    native = SERVICE_ARG_NATIVE_TYPES[var_type]
                service_template_args.append(native)
                func_args.append((native, name))
            strings = _action_strings(conf, has_metadata, has_optional)
            table = _add_action_strings(index, strings)
            # A call that can respond is unregistered once every action has finished
            after = None
            if not is_none:
                server = automation.parent_ref(var)
                after = [
                    f"if (call_id != 0)\n  {server}->unregister_active_action_call(call_id);"
                ]
            fn, build = automation.declare_automation_function(func_args, conf, after)
            templ = cg.TemplateArguments(fn, supports_response, *service_template_args)
            # Key is hashed here because the name is not readable at runtime on ESP8266
            services.append(
                cg.new_Pvariable(
                    conf[CONF_TRIGGER_ID], templ, table, fnv1_hash(conf[CONF_ACTION])
                )
            )
            await build()
        # Register all services at once - single allocation, no reallocations
        cg.add(var.initialize_user_services(services))

    if (wizard_config := config.get(wizard.CONF_WIZARD)) is not None:
        await wizard.to_code(wizard_config)

    for conf_key in (
        CONF_ON_CLIENT_CONNECTED,
        CONF_ON_CLIENT_DISCONNECTED,
        CONF_ON_CLIENT_SYNCED,
    ):
        if (automation_conf := config.get(conf_key)) is not None:
            # on_client_connected -> USE_API_CLIENT_CONNECTED_TRIGGER
            cg.add_define(f"USE_API_{conf_key.removeprefix('on_').upper()}_TRIGGER")
            await automation.build_callback_automation(
                var,
                f"set_{conf_key}_callback",
                automation.owning_args(
                    [(cg.StringRef, "client_info"), (cg.StringRef, "client_address")],
                    automation_conf,
                ),
                automation_conf,
            )

    if (encryption_config := config.get(CONF_ENCRYPTION, None)) is not None:
        if key := encryption_config.get(CONF_KEY):
            cg.add(var.set_noise_psk(new_psk_progmem(key)))
            cg.add_define("USE_API_NOISE_PSK_FROM_YAML")
        else:
            # No key provided, but encryption desired
            # Until a key is set, the device accepts both Noise connections
            # using the well-known all-zeros PSK (preferred: the key travels
            # encrypted, protecting against passive sniffing) and plaintext
            # connections (deprecated, remove after 2027.2.0) so a client can
            # provide a noise key and the device then switches to noise only.
            # The key will be saved in flash and used for future connections
            # and plaintext disabled. Only a factory reset can remove it.
            cg.add_define("USE_API_PLAINTEXT")
        cg.add_define("USE_API_NOISE")
        enable_spare_ephemeral()
    else:
        cg.add_define("USE_API_PLAINTEXT")

    # The loop turns off while idle; socket data, queued work and the next timed check turn it back on.
    # Camera frames and outgoing connections have no wake, so those configs keep it running.
    # A connect state listener wakes it when the network is lost; the modem has none, so it keeps it running.
    from esphome.components import socket

    # Socket data wakes it only through lwIP fast select
    socket_wake = CORE.is_esp32 and socket.fast_select_enabled()
    if (
        suspend_loop_enabled()
        and socket_wake
        and CONF_OUTGOING_CONNECTION not in config
        and "camera" not in CORE.loaded_integrations
        and "modem" not in CORE.loaded_integrations
    ):
        cg.add_build_flag("-DUSE_API_IDLE_LOOP_OFF")
        from esphome.components import ethernet, openthread, wifi

        # Matches the USE_WIFI, USE_ETHERNET and USE_OPENTHREAD subscriptions in setup()
        for name, interface in (
            ("wifi", wifi),
            ("ethernet", ethernet),
            ("openthread", openthread),
        ):
            if name in CORE.loaded_integrations:
                interface.request_connect_state_listener()

    if (outgoing := config.get(CONF_OUTGOING_CONNECTION)) is not None:
        cg.add_define("USE_API_OUTGOING_CONNECTION")
        if (host := outgoing.get(CONF_HOST)) is not None:
            cg.add_define("API_OUTGOING_CONNECTION_HOST", str(host))
        cg.add_define("API_OUTGOING_CONNECTION_PORT", outgoing[CONF_PORT])
        cg.add_define("API_OUTGOING_CONNECTION_DELAY", outgoing[CONF_DELAY])

    cg.add_define("USE_API")
    cg.add_global(api_ns.using)


KEY_VALUE_SCHEMA = cv.Schema({cv.string: cv.templatable(cv.string_strict)})

_ID_CALL_PROG = re.compile(r"\bid\s*\(")


# Remove before 2027.3.0: untagged strings that look like lambda source keep
# being compiled as lambdas during the deprecation window
def _coerce_implicit_lambda(value: Any) -> Any:
    if not isinstance(value, str):
        return value
    if cv.looks_like_returning_lambda(value):
        _LOGGER.warning(
            "[api] The 'variables' value '%s' looks like a lambda but is "
            "missing the !lambda tag. It is compiled as a lambda for now but "
            "will be sent as literal text from 2027.3.0. Add !lambda to keep "
            "it evaluated; literal text belongs under 'data:'.",
            value,
        )
        # cv.templatable runs returning_lambda on the coerced Lambda
        return cv.lambda_(value)
    if _ID_CALL_PROG.search(value):
        # lambda source without a return: issue 5394's mistake class
        _LOGGER.warning(
            "[api] The 'variables' value '%s' is sent as literal text; wrap "
            "it in !lambda 'return ...;' to evaluate it instead.",
            value,
        )
    return value


# Static strings or !lambda values. cv.templatable stays introspectable for
# schema tooling; removing the shim leaves KEY_VALUE_SCHEMA.
VARIABLES_SCHEMA = cv.Schema(
    {cv.string: cv.All(_coerce_implicit_lambda, cv.templatable(cv.string_strict))}
)

# The action stores each map's entry count in a uint8_t
_FIELD_MAP_MAX = 255
DATA_FIELDS_SCHEMA = cv.All(KEY_VALUE_SCHEMA, cv.Length(max=_FIELD_MAP_MAX))
VARIABLES_FIELDS_SCHEMA = cv.All(VARIABLES_SCHEMA, cv.Length(max=_FIELD_MAP_MAX))


def _validate_response_config(config: ConfigType) -> ConfigType:
    if config[CONF_CAPTURE_RESPONSE] and CONF_ON_SUCCESS not in config:
        raise cv.Invalid(
            f"`{CONF_CAPTURE_RESPONSE}: true` requires `{CONF_ON_SUCCESS}` to be set.",
            path=[CONF_CAPTURE_RESPONSE],
        )

    if config[CONF_CAPTURE_RESPONSE]:
        _get_data().needs_json = True

    return config


HOMEASSISTANT_ACTION_ACTION_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(APIServer),
            cv.Exclusive(CONF_SERVICE, group_of_exclusion=CONF_ACTION): cv.templatable(
                cv.string
            ),
            cv.Exclusive(CONF_ACTION, group_of_exclusion=CONF_ACTION): cv.templatable(
                cv.string
            ),
            cv.Optional(CONF_DATA, default={}): DATA_FIELDS_SCHEMA,
            cv.Optional(CONF_DATA_TEMPLATE, default={}): DATA_FIELDS_SCHEMA,
            cv.Optional(CONF_VARIABLES, default={}): VARIABLES_FIELDS_SCHEMA,
            cv.Optional(CONF_RESPONSE_TEMPLATE): cv.templatable(cv.string),
            cv.Optional(CONF_CAPTURE_RESPONSE, default=False): cv.boolean,
            cv.Optional(CONF_ON_SUCCESS): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
        }
    ),
    cv.has_exactly_one_key(CONF_SERVICE, CONF_ACTION),
    cv.rename_key(CONF_SERVICE, CONF_ACTION),
    cv.only_when(CONF_RESPONSE_TEMPLATE, CONF_CAPTURE_RESPONSE, True),
    _validate_response_config,
)


async def _service_call_table(
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
    service: Any,
    groups: tuple[dict[str, Any], ...],
) -> list[Expression | int]:
    """Return the name and the data, data_template and variables ``groups`` in one shared
    flash table, then the size of each map."""
    cg.add_define("USE_API_HOMEASSISTANT_SERVICES")
    field_type = HomeAssistantField.template(template_arg)
    # A lambda may keep static state, so a table with lambdas is never shared
    has_lambda = cg.is_template(service) or any(
        cg.is_template(value) for group in groups for value in group.values()
    )

    async def field(key: str | None, value: Any, output_type: Any = None) -> Expression:
        key_exp = cg.nullptr if key is None else cg.shared_progmem_string(key)
        if cg.is_template(value):
            # output_type=None lets lambdas return numbers or char pointers; C++ converts them
            lam = await cg.process_lambda(value, args, return_type=output_type)
            return cg.RawExpression(f"{field_type}::from_lambda({key_exp}, {lam})")
        return cg.ArrayInitializer(key_exp, cg.shared_progmem_string(value), cg.nullptr)

    entries = [await field(None, service, cg.std_string)]
    for group in groups:
        for key, value in group.items():
            entries.append(await field(key, value))
    table = cg.shared_progmem_array(
        "ha_action_fields",
        field_type,
        cg.ArrayInitializer(*entries, multiline=True),
        share=not has_lambda,
    )
    return [table, *(len(g) for g in groups)]


async def _send_service_call(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
    is_event: bool,
    service: Any,
    groups: tuple[dict[str, Any], ...],
) -> MockObj:
    """Send the action or event from a generated function, without waiting for a response."""
    server = automation.parent_ref(await cg.get_variable(config[CONF_ID]))
    table, *counts = await _service_call_table(template_arg, args, service, groups)
    call = api_ns.send_homeassistant_fields(
        server,
        is_event,
        automation.parent_ref(table),
        *counts,
        *(MockObj(name) for _, name in args),
    )
    return automation.apply_statements_action(
        action_id, template_arg, args, [str(cg.statement(call))]
    )


def _service_call_fields(config: ConfigType) -> tuple[dict[str, Any], ...]:
    return config[CONF_DATA], config[CONF_DATA_TEMPLATE], config[CONF_VARIABLES]


# synchronous=False: when on_success/on_error is configured, play() stores the
# trigger args until the HomeassistantActionResponse arrives, so non-owning args
# (StringRef into the API receive buffer) must not be used.
@automation.register_action(
    "homeassistant.action",
    automation.ApplyAction,
    HOMEASSISTANT_ACTION_ACTION_SCHEMA,
    synchronous=False,
)
@automation.register_action(
    "homeassistant.service",
    automation.ApplyAction,
    HOMEASSISTANT_ACTION_ACTION_SCHEMA,
    synchronous=False,
)
async def homeassistant_service_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    on_error = config.get(CONF_ON_ERROR)
    on_success = config.get(CONF_ON_SUCCESS)
    if not on_error and not on_success:
        return await _send_service_call(
            config,
            action_id,
            template_arg,
            args,
            False,
            config[CONF_ACTION],
            _service_call_fields(config),
        )

    # Waiting for the response needs an object that holds the callbacks
    cg.add_define("USE_API_HOMEASSISTANT_ACTION_RESPONSES")
    action_id.type = HomeAssistantServiceCallAction
    var = cg.new_Pvariable(
        action_id,
        template_arg,
        await cg.get_variable(config[CONF_ID]),
        *await _service_call_table(
            template_arg, args, config[CONF_ACTION], _service_call_fields(config)
        ),
    )

    if on_error:
        cg.add_define("USE_API_HOMEASSISTANT_ACTION_RESPONSES_ERRORS")
        error_args = [(cg.std_string, "error"), *args]
        callback = await automation.build_trigger_callback(
            error_args, on_error, params=error_args
        )
        cg.add(var.set_on_error(callback))

    if on_success:
        if config[CONF_CAPTURE_RESPONSE]:
            cg.add_define("USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON")
            success_args = [(cg.JsonObjectConst, "response"), *args]
            callback = await automation.build_trigger_callback(
                success_args, on_success, params=success_args
            )
            cg.add(var.set_on_success_with_response(callback))

            if response_template := config.get(CONF_RESPONSE_TEMPLATE):
                templ = await cg.templatable(response_template, args, cg.std_string)
                cg.add(var.set_response_template(templ))

        else:
            cg.add_define("USE_API_HOMEASSISTANT_ACTION_RESPONSES_SUCCESS")
            callback = await automation.build_trigger_callback(
                args, on_success, params=args
            )
            cg.add(var.set_on_success(callback))

    return var


def validate_homeassistant_event(value: Any) -> str:
    value = cv.string(value)
    if not value.startswith("esphome."):
        raise cv.Invalid(
            "ESPHome can only generate Home Assistant events that begin with "
            "esphome. For example 'esphome.xyz'"
        )
    return value


HOMEASSISTANT_EVENT_ACTION_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(APIServer),
        cv.Required(CONF_EVENT): validate_homeassistant_event,
        cv.Optional(CONF_DATA, default={}): DATA_FIELDS_SCHEMA,
        cv.Optional(CONF_DATA_TEMPLATE, default={}): DATA_FIELDS_SCHEMA,
        cv.Optional(CONF_VARIABLES, default={}): VARIABLES_FIELDS_SCHEMA,
    }
)


# synchronous=True is safe here: the event schema has no on_success/on_error,
# so play() never stores the trigger args.
@automation.register_action(
    "homeassistant.event",
    automation.ApplyAction,
    HOMEASSISTANT_EVENT_ACTION_SCHEMA,
    synchronous=True,
)
async def homeassistant_event_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    return await _send_service_call(
        config,
        action_id,
        template_arg,
        args,
        True,
        config[CONF_EVENT],
        _service_call_fields(config),
    )


HOMEASSISTANT_TAG_SCANNED_ACTION_SCHEMA = cv.maybe_simple_value(
    {
        cv.GenerateID(): cv.use_id(APIServer),
        cv.Required(CONF_TAG): cv.templatable(cv.string_strict),
    },
    key=CONF_TAG,
)


@automation.register_action(
    "homeassistant.tag_scanned",
    automation.ApplyAction,
    HOMEASSISTANT_TAG_SCANNED_ACTION_SCHEMA,
    synchronous=True,
)
async def homeassistant_tag_scanned_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    return await _send_service_call(
        config,
        action_id,
        template_arg,
        args,
        True,
        "esphome.tag_scanned",
        ({"tag_id": config[CONF_TAG]}, {}, {}),
    )


CONF_SUCCESS = "success"
CONF_ERROR_MESSAGE = "error_message"
# Named from global scope, so a trigger argument cannot shadow it
_STRING_REF = MockObj("::esphome::StringRef", "::")


def _validate_api_respond_data(config: ConfigType) -> ConfigType:
    """Set flag during validation so AUTO_LOAD can include json component."""
    if CONF_DATA in config:
        _get_data().needs_json = True
    return config


API_RESPOND_ACTION_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(APIServer),
            cv.Optional(CONF_SUCCESS, default=True): cv.templatable(cv.boolean),
            cv.Optional(CONF_ERROR_MESSAGE, default=""): cv.templatable(cv.string),
            cv.Optional(CONF_DATA): cv.lambda_,
        }
    ),
    _validate_api_respond_data,
)


@automation.register_action(
    "api.respond",
    automation.ApplyAction,
    API_RESPOND_ACTION_SCHEMA,
    synchronous=True,
)
async def api_respond_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    # Validate that api.respond is used inside an API action context.
    # We can't easily validate this at config time since the schema validation
    # doesn't have access to the parent action context. Validating here in to_code
    # is still much better than a cryptic C++ compile error.
    if not any(name == "call_id" for _, name in args):
        raise EsphomeError(
            "api.respond can only be used inside an API action's 'then:' block. "
            "The 'call_id' variable is required to send a response."
        )

    cg.add_define("USE_API_USER_DEFINED_ACTION_RESPONSES")
    server = automation.parent_ref(await cg.get_variable(config[CONF_ID]))
    # Lambdas are bound in order before the response is sent
    statements: list[str] = []
    if isinstance(success := config[CONF_SUCCESS], Lambda):
        statements.append(
            await automation.bind_lambda(success, args, cg.bool_, "esphome__success")
        )
        success = MockObj("esphome__success")
    if isinstance(error := config[CONF_ERROR_MESSAGE], Lambda):
        statements.append(
            await automation.bind_lambda(
                error, args, cg.std_string, "esphome__error_message"
            )
        )
        error = _STRING_REF(MockObj("esphome__error_message"))
    else:
        error = _STRING_REF.from_lit(error)
    call_id = MockObj("call_id")
    if CONF_DATA not in config:
        call = server.send_action_response(call_id, success, error)
    else:
        cg.add_define("USE_API_USER_DEFINED_ACTION_RESPONSES_JSON")
        # Fills root; only args the lambda names are copied, so it may modify them
        data = await automation.call_user_lambda(
            config[CONF_DATA], [*args, (cg.JsonObject, "root")], cg.void
        )
        build = LambdaExpression((data, ";"), [(cg.JsonObject, "root")], capture="&")
        # Optional mode passes bool return_response right after call_id (repeat: may put iteration first)
        after = [name for _, name in args].index("call_id") + 1
        optional = [(str(t), n) for t, n in args[after : after + 1]] == [
            ("bool", "return_response")
        ]
        data_args = [MockObj("return_response")] if optional else []
        call = server.send_action_response_json(
            call_id, success, error, build, *data_args
        )
    statements.append(str(cg.statement(call)))
    return automation.apply_statements_action(action_id, template_arg, args, statements)


API_CONNECTED_CONDITION_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(APIServer),
        cv.Optional(CONF_STATE_SUBSCRIPTION_ONLY, default=False): cv.templatable(
            cv.boolean
        ),
    }
)


automation.register_apply_condition(
    "api.connected",
    API_CONNECTED_CONDITION_SCHEMA,
    automation.ApplyCall(
        "is_connected({})", ((CONF_STATE_SUBSCRIPTION_ONLY, cg.bool_),)
    ),
)


# user_services.cpp is only needed when user defined actions exist; the
# frame helpers are fully #ifdef'd on the protocol defines set in to_code
# (both are set when encryption is configured without a key).
_define_filter = filter_source_files_from_defines(
    {
        "user_services.cpp": "USE_API_USER_DEFINED_ACTIONS",
        "api_frame_helper_noise.cpp": "USE_API_NOISE",
        "api_frame_helper_plaintext.cpp": "USE_API_PLAINTEXT",
        "api_wizard.cpp": "USE_API_WIZARD",
        "api_outgoing_connection.cpp": "USE_API_OUTGOING_CONNECTION",
    }
)


def FILTER_SOURCE_FILES() -> list[str]:
    files_to_filter = _define_filter()

    # api_pb2_dump.cpp is only needed when HAS_PROTO_MESSAGE_DUMP is defined
    # This is a particularly large file that still needs to be opened and read
    # all the way to the end even when ifdef'd out
    #
    # HAS_PROTO_MESSAGE_DUMP is defined when ESPHOME_LOG_HAS_VERY_VERBOSE is set,
    # which happens when the logger level is VERY_VERBOSE
    if get_logger_level() != "VERY_VERBOSE":
        files_to_filter.append("api_pb2_dump.cpp")

    return files_to_filter

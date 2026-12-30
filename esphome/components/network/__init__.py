from collections.abc import Callable
from dataclasses import dataclass, field
import ipaddress
import logging
from typing import Any

import esphome.codegen as cg
from esphome.components.esp32 import add_idf_sdkconfig_option
from esphome.components.psram import is_guaranteed as psram_is_guaranteed
from esphome.components.socket import needs_tcp
from esphome.components.zephyr import zephyr_add_prj_conf
import esphome.config_validation as cv
from esphome.const import (
    CONF_AP,
    CONF_CHECK,
    CONF_ENABLE_IPV6,
    CONF_ETHERNET,
    CONF_ID,
    CONF_INTERVAL,
    CONF_MIN_IPV6_ADDR_COUNT,
    CONF_PRIORITY,
    CONF_TIMEOUT,
    CONF_WIFI,
)
from esphome.core import CORE, CoroPriority, core_data_accessor, coroutine_with_priority
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@esphome/core"]
AUTO_LOAD = ["mdns"]
DOMAIN = "network"

_LOGGER = logging.getLogger(__name__)

# High performance networking tracking infrastructure
# Components can request high performance networking and this configures lwip and WiFi settings
KEY_HIGH_PERFORMANCE_NETWORKING = "high_performance_networking"  # lwip tier
KEY_HIGH_PERFORMANCE_WIFI = "high_performance_wifi"  # WiFi driver buffers
CONF_ENABLE_HIGH_PERFORMANCE = "enable_high_performance"
CONF_TCP_SEND_BUFFER = "tcp_send_buffer"
CONF_TARGETS = "targets"
CONF_FAILURES = "failures"
CONF_SUCCESSES = "successes"

# Upper bound for 'check: targets:'. Every target costs one echo request per round and
# probed interface, on a cellular uplink that is billed traffic.
MAX_CHECK_TARGETS = 4
# Lower bounds for 'check: interval:' and 'check: timeout:'. A shorter timeout fails rounds
# on an uplink that only answers slowly, as cellular and congested links do, and the route
# would leave a working interface. A shorter interval adds probe traffic and load on the
# targets without detecting a dead uplink much sooner, since that takes several failed rounds.
MIN_CHECK_TIMEOUT = cv.TimePeriod(milliseconds=500)
MIN_CHECK_INTERVAL = cv.TimePeriod(seconds=1)
# Upper bound for 'check: interval:'. The runtime keeps the interval and timeout as 32-bit
# milliseconds; a day stays well inside that range, and the timeout is shorter than the interval.
MAX_CHECK_INTERVAL = cv.TimePeriod(days=1)

# TCP receive window of the optimized lwip tier (PSRAM not guaranteed)
TCP_WND_OPTIMIZED = 65534
# Ethernet drivers keep every queued frame in internal RAM, so ethernet-only builds
# get a window sized for a LAN round trip and the stock lwip input mailbox. Dual
# wifi + ethernet builds keep wifi's sizes; the ethernet component moves their
# received frames to PSRAM instead.
TCP_WND_ETHERNET = 16384
TCPIP_RECVMBOX_ETHERNET = 32
TCPIP_RECVMBOX_OPTIMIZED = 64

# lwIP queues at most this many unsent/unacked bytes per TCP socket; the
# stock ESP-IDF default (5744 bytes) stalls bursty senders like a Bluetooth
# proxy streaming GATT notifications. Bounds follow the lwIP guidance for the
# default 1440 byte MSS: at least 2 x MSS, at most 65535 without window
# scaling. The cap is kept even when window scaling is on (high performance
# with PSRAM) as a deliberate conservative bound.
TCP_SEND_BUFFER_MIN = 2880
TCP_SEND_BUFFER_MAX = 65535

CONF_ENABLE_IPV4 = "enable_ipv4"


@dataclass
class NetworkData:
    require_ipv4: set[str] = field(default_factory=set)
    require_ipv6: set[str] = field(default_factory=set)
    request_ipv4_off: set[str] = field(default_factory=set)


# Network priority tracking infrastructure
# Components can query this to determine their relative setup priority.
# CORE.data[KEY_NETWORK_PRIORITY] is a list of dicts of the form
# {"interface": "ethernet"}, in user-declared order.
KEY_NETWORK_PRIORITY = "network_priority"

# Only interfaces whose component already calls get_network_priority() are
# accepted in the priority list. openthread will be added here when it wires up
# its setup-priority consumer in its own to_code.
VALID_NETWORK_TYPES = ["ethernet", "modem", "wifi"]

# Interfaces NetworkComponent::loop() knows how to arbitrate the default route
# for. Deliberately NOT derived from VALID_NETWORK_TYPES: extending that list
# without extending the C++ arbitration (and then this set) is caught in
# _final_validate() as a config error instead of a silently mis-routed interface.
ARBITRATED_NETWORK_TYPES = frozenset({"ethernet", "modem", "wifi"})

# Setup priority base values — first in list gets the highest priority.
#
# The base equals the historical setup_priority::WIFI / ::ETHERNET default
# (250.0), so a single-entry wifi or ethernet list yields exactly the same setup
# order as a config with no priority block. The modem's own default is one above
# (just before Wi-Fi), so a listed modem sets up at the list's value instead.
# Subsequent entries step down by a small amount to break ties without crossing
# other priority bands.
#
# Important: must stay strictly less than setup_priority::AFTER_BLUETOOTH
# (300.0), which NetworkComponent itself uses — otherwise the highest-priority
# interface could tie with NetworkComponent and run before esp_netif_init().
NETWORK_PRIORITY_BASE = 250.0
NETWORK_PRIORITY_STEP = 5.0

# Lower-bound guard. The lowest-priority entry gets
# NETWORK_PRIORITY_BASE - (len - 1) * NETWORK_PRIORITY_STEP, which must stay
# strictly above setup_priority::AFTER_WIFI (200.0, see esphome/core/component.h)
# so a long priority list never drops an interface into the band used by
# components that expect to run after the network is up. There is ample headroom
# for the three types today; this check raises if a future expansion of
# VALID_NETWORK_TYPES would silently cross that band. Uses an explicit raise
# rather than a bare assert so the guard isn't stripped under python -O/-OO.
_SETUP_PRIORITY_AFTER_WIFI = 200.0
if (
    NETWORK_PRIORITY_BASE - (len(VALID_NETWORK_TYPES) - 1) * NETWORK_PRIORITY_STEP
    <= _SETUP_PRIORITY_AFTER_WIFI
):
    raise ValueError(
        "network: priority: list is long enough to cross setup_priority::AFTER_WIFI"
    )

network_ns = cg.esphome_ns.namespace("network")
NetworkComponent = network_ns.class_("NetworkComponent", cg.Component)

_request_active_interface_listener_slot = cg.slot_counter(
    "NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT"
)


def has_active_interface() -> bool:
    """Return True when NetworkComponent tracks the interface holding the default route.

    That is ESP32 with more than one interface in 'network: priority:', the same
    condition that emits USE_NETWORK_DEFAULT_ROUTE.
    """
    return CORE.is_esp32 and len(CORE.config.get(DOMAIN, {}).get(CONF_PRIORITY, [])) > 1


async def request_active_interface_listener() -> cg.MockObj | None:
    """Reserve an active interface callback slot; call once per callback from to_code.

    Returns the NetworkComponent to pass the callback to with add_active_interface_callback(),
    called from the main loop when the interface holding the default route changes. Returns
    None, and reserves nothing, when has_active_interface() is False; the caller then needs
    another way to follow interface changes.
    """
    if not has_active_interface():
        return None
    _request_active_interface_listener_slot()
    return await cg.get_variable(CORE.config[DOMAIN][CONF_ID])


async def register_active_interface_listener(listener: cg.MockObj) -> bool:
    """Deprecated, removed in 2027.7.0: use request_active_interface_listener() and
    add_active_interface_callback() instead."""
    _LOGGER.warning(
        "network.register_active_interface_listener() is deprecated and will be removed in "
        "2027.7.0; use network.request_active_interface_listener() and "
        "add_active_interface_callback() instead"
    )
    if (network := await request_active_interface_listener()) is None:
        return False
    cg.add(network.add_active_interface_listener(listener))
    return True


IPAddress = network_ns.class_("IPAddress")


def _request_high_performance(config: ConfigType) -> ConfigType:
    """``enable_high_performance: true`` makes the same request a component makes."""
    if config.get(CONF_ENABLE_HIGH_PERFORMANCE):
        require_high_performance_networking()
    return config


def _register_provisioning_source(config: ConfigType) -> ConfigType:
    """Register network connectivity as a provisioning source.

    The network component is auto-loaded whenever an interface (wifi, ethernet, ...)
    is configured, so a device with connectivity always has this source: it is
    considered provisioned once it has connected via any interface, and
    `provisioning:` is valid without another source.
    """
    from esphome.components import provisioning

    provisioning.register_source("network")
    return config


def ip_address_literal(ip: str | int | None) -> cg.MockObj:
    """Generate an IPAddress with compile-time initialization instead of runtime parsing.

    This function parses the IP address in Python during code generation and generates
    a call to the 4-octet constructor (IPAddress(192, 168, 1, 1)) instead of the
    string constructor (IPAddress("192.168.1.1")). This eliminates runtime string
    parsing overhead and reduces flash usage on embedded systems.

    Args:
        ip: IP address as string (e.g., "192.168.1.1"), ipaddress.IPv4Address, or None

    Returns:
        IPAddress expression that uses 4-octet constructor for efficiency
    """
    if ip is None:
        return IPAddress(0, 0, 0, 0)

    try:
        # Parse using Python's ipaddress module
        ip_obj = ipaddress.ip_address(ip)
    except (ValueError, TypeError):
        pass
    else:
        # Only support IPv4 for now
        if isinstance(ip_obj, ipaddress.IPv4Address):
            # Extract octets from the packed bytes representation
            octets = ip_obj.packed
            # Generate call to 4-octet constructor: IPAddress(192, 168, 1, 1)
            return IPAddress(octets[0], octets[1], octets[2], octets[3])

    # Fallback to string constructor if parsing fails
    return IPAddress(str(ip))


def add_use_address(var: cg.MockObj, use_address: str) -> None:
    """Generate a set_use_address() call only when the address must be baked in.

    The default "<name>.local" is not stored in the firmware; it is rebuilt at
    runtime from the device name (see network::get_use_address_to()), which also
    picks up the MAC suffix when name_add_mac_suffix is enabled. A compile-time
    string could never include that suffix, so baking it in would log the wrong
    address.
    """
    if use_address != f"{CORE.name}.local":
        cg.add(var.set_use_address(use_address))


def require_high_performance_networking() -> None:
    """Request high performance networking for network and WiFi.

    Call this from components that need optimized network performance for streaming
    or high-throughput data transfer. This enables high performance mode which
    configures both lwip TCP settings and WiFi driver settings for improved
    network performance.

    Settings applied (ESP-IDF only):
    - lwip: Larger TCP buffers, windows, and mailbox sizes
    - WiFi: Increased RX/TX buffers, AMPDU aggregation, PSRAM allocation (set by wifi component)

    Configuration is PSRAM-aware:
    - With PSRAM guaranteed: Aggressive settings (512 RX buffers, 128KB TCP windows)
    - Without PSRAM: Conservative optimized settings (64 buffers, 65KB TCP windows)
    - Ethernet only: 16KB TCP windows regardless of PSRAM, because ESP-IDF
      ethernet drivers keep received frames in internal RAM

    Example:
        from esphome.components import network

        def _request_high_performance_networking(config):
            network.require_high_performance_networking()
            return config

        CONFIG_SCHEMA = cv.All(
            ...,
            _request_high_performance_networking,
        )
    """
    CORE.data[KEY_HIGH_PERFORMANCE_NETWORKING] = True
    require_high_performance_wifi()


def require_high_performance_wifi() -> None:
    """Request only the WiFi driver part of high performance networking.

    For traffic that passes through the device below its own sockets, such as the
    NAT of a WISP access point: more RX/TX buffers, AMPDU aggregation and a deeper
    lwip input mailbox help every forwarded packet, while the larger TCP windows
    would only serve the device's own connections and cost internal RAM for nothing.
    ``network: enable_high_performance: false`` turns the mailbox part off like the
    lwip tier, but does not undo a component's request for the WiFi driver settings.
    """
    CORE.data[KEY_HIGH_PERFORMANCE_WIFI] = True


def has_high_performance_wifi() -> bool:
    """True when a component or the config key asked for the WiFi driver settings."""
    return CORE.data.get(KEY_HIGH_PERFORMANCE_WIFI, False)


def has_high_performance_networking() -> bool:
    """Check if high performance networking mode is enabled.

    Returns True when high performance networking has been requested by a
    component or explicitly enabled in the network configuration. This indicates
    that lwip and WiFi will use optimized buffer sizes and settings.

    This function should be called during code generation (to_code phase) by
    components that need to apply performance-related settings.

    Returns:
        bool: True if high performance networking is enabled, False otherwise
    """
    return CORE.data.get(KEY_HIGH_PERFORMANCE_NETWORKING, False)


_get_data = core_data_accessor(DOMAIN, NetworkData)


def _ip_request(
    update: Callable[[NetworkData], None],
) -> Callable[[ConfigType], ConfigType]:
    def validator(config: ConfigType) -> ConfigType:
        update(_get_data())
        return config

    return validator


def ipv4_enabled() -> bool:
    """Return whether IPv4 is enabled after final validation. Call during code generation."""
    return CORE.config[DOMAIN][CONF_ENABLE_IPV4]


def require_ipv4(*path: str) -> Callable[[ConfigType], ConfigType]:
    """Return a validator declaring that the component or option at `path` needs IPv4."""
    return _ip_request(lambda data: data.require_ipv4.add(": ".join(path)))


def require_ipv6(name: str) -> Callable[[ConfigType], ConfigType]:
    """Return a validator declaring that component `name` needs IPv6."""
    return _ip_request(lambda data: data.require_ipv6.add(name))


def request_ipv4_off(name: str) -> Callable[[ConfigType], ConfigType]:
    """Return a validator asking for IPv4 to default to off, on behalf of `name`."""
    return _ip_request(lambda data: data.request_ipv4_off.add(name))


def get_network_priority(iface: str) -> float | None:
    """Get the setup priority for the given network interface type.

    Returns the float setup priority for ``iface`` based on the order declared
    under ``network: priority:``.  Interfaces listed first receive a higher
    setup priority so they are initialised before lower-priority ones.

    If no ``network: priority:`` has been configured this returns ``None`` and
    the calling component should fall back to its own default setup priority.

    Args:
        iface: Interface type string (case-insensitive). Currently ``"ethernet"``,
               ``"modem"`` or ``"wifi"`` — the only types the priority-list
               validator accepts; ``"openthread"`` is planned but not yet
               supported. An interface not present in the configured list
               returns ``None``.

    Returns:
        float setup priority, or None if no priority list was configured.

    Example usage inside a component's ``to_code``. Emit the override before
    ``register_component`` so an explicit ``setup_priority:`` on the component
    still wins::

        from esphome.components import network

        async def to_code(config):
            var = cg.new_Pvariable(config[CONF_ID])

            prio = network.get_network_priority("ethernet")
            if prio is not None:
                cg.set_setup_priority(var, prio)

            await cg.register_component(var, config)
            ...
    """
    priority_list = CORE.data.get(KEY_NETWORK_PRIORITY)
    if priority_list is None:
        return None
    iface_lower = iface.lower()
    for idx, entry in enumerate(priority_list):
        if entry["interface"] == iface_lower:
            return NETWORK_PRIORITY_BASE - (idx * NETWORK_PRIORITY_STEP)
    return None


# Network interfaces a config can bring up; each exists at most once
INTERFACE_WIFI_STA = "wifi_sta"
INTERFACE_WIFI_AP = "wifi_ap"
INTERFACE_ETHERNET = "ethernet"


def configured_interfaces() -> frozenset[str]:
    """Return the network interfaces the config brings up.

    Any ``wifi:`` block brings up the station interface, plus the access point when it has ``ap:``.
    """
    interfaces: set[str] = set()
    if (wifi_config := CORE.config.get(CONF_WIFI)) is not None:
        interfaces.add(INTERFACE_WIFI_STA)
        if CONF_AP in wifi_config:
            interfaces.add(INTERFACE_WIFI_AP)
    if CONF_ETHERNET in CORE.config:
        interfaces.add(INTERFACE_ETHERNET)
    return frozenset(interfaces)


def get_priority_interfaces_from_full_config(full_config: ConfigType) -> set[str]:
    """Return the set of interface names declared in ``network: priority:``.

    Reads from the full validated config (``fv.full_config.get()``) and is
    intended for use inside ``FINAL_VALIDATE_SCHEMA`` hooks, before
    ``to_code`` has run and ``CORE.data`` has been populated.  Returns an
    empty set if no priority list was configured.
    """
    return {
        entry["interface"]
        for entry in full_config.get(DOMAIN, {}).get(CONF_PRIORITY, [])
    }


def _configured_interfaces(full_config: ConfigType) -> list[str]:
    """Return the configured interfaces that can carry the device's traffic.

    A Wi-Fi that stays an access point does not count: it never holds the
    default route, so it has no place in the priority order.
    """
    interfaces = [
        iface
        for iface in VALID_NETWORK_TYPES
        if iface != CONF_WIFI and iface in full_config
    ]
    if (wifi_config := full_config.get(CONF_WIFI)) is not None:
        from esphome.components.wifi import wifi_stays_ap_only

        if not wifi_stays_ap_only(wifi_config, full_config):
            interfaces.append(CONF_WIFI)
    return interfaces


def _validate_check(config: ConfigType) -> ConfigType:
    if config[CONF_TIMEOUT] >= config[CONF_INTERVAL]:
        raise cv.Invalid(
            f"'{CONF_TIMEOUT}' must be shorter than '{CONF_INTERVAL}'", [CONF_TIMEOUT]
        )
    return config


# network: check: probes each interface that could hold the default route with ICMP
# echo requests sent through that interface, and the arbitration passes over an
# interface that is connected but no longer carries traffic.
CHECK_SCHEMA = cv.All(
    cv.Schema(
        {
            # Addresses, not host names: the check must not depend on DNS, which
            # itself needs a working uplink.
            cv.Required(CONF_TARGETS): cv.All(
                cv.ensure_list(cv.ipv4address),
                cv.Length(min=1, max=MAX_CHECK_TARGETS),
            ),
            cv.Optional(CONF_INTERVAL, default="30s"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=MIN_CHECK_INTERVAL, max=MAX_CHECK_INTERVAL),
            ),
            cv.Optional(CONF_TIMEOUT, default="2s"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=MIN_CHECK_TIMEOUT),
            ),
            cv.Optional(CONF_FAILURES, default=3): cv.int_range(min=1, max=255),
            cv.Optional(CONF_SUCCESSES, default=2): cv.int_range(min=1, max=255),
        }
    ),
    _validate_check,
)


def _consume_check_sockets(config: ConfigType) -> ConfigType:
    """Register the raw ICMP sockets of the check.

    Each probed interface holds one socket while it is probed. The lowest-ranked
    connected interface is never probed, so at most all listed interfaces but one
    are probed at once. Raw sockets come from the same lwIP socket pool as TCP and
    UDP sockets; they are registered as UDP because the pool is sized from the sum,
    and the consumer name tells them apart in the socket log.
    """
    if CONF_CHECK in config:
        from esphome.components import socket

        socket.consume_sockets(
            len(config.get(CONF_PRIORITY, [])) - 1,
            "network_check_raw_icmp",
            socket.SocketType.UDP,
        )(config)
    return config


def _validate_priority_list(value: Any) -> list[dict[str, str]]:
    """Validate and normalize the priority list, rejecting duplicates.

    Each entry is the name of one network interface (one of
    ``VALID_NETWORK_TYPES``). Mixed-case input is accepted and normalized
    to lowercase.  The normalized list is a list of dicts of the form
    ``{"interface": "ethernet"}`` so that future per-entry options can be
    added without breaking call sites.
    """
    raw = cv.ensure_list(cv.one_of(*VALID_NETWORK_TYPES, lower=True))(value)
    entries = [{"interface": iface} for iface in raw]
    interfaces = [e["interface"] for e in entries]
    if len(interfaces) != len(set(interfaces)):
        raise cv.Invalid("Duplicate entries are not allowed in 'priority'")
    return entries


# Shared so _final_validate()'s auto-flip to True enforces the same version floor as
# the schema does for a user-typed 'enable_ipv6: true'.
_ENABLE_IPV6_FRAMEWORK_VERSION_VALIDATOR = cv.require_framework_version(
    bk72xx_arduino=cv.Version(1, 7, 0),
    esp_idf=cv.Version(0, 0, 0),
    esp32_arduino=cv.Version(0, 0, 0),
    esp8266_arduino=cv.Version(0, 0, 0),
    host=cv.Version(0, 0, 0),
    rp2_arduino=cv.Version(0, 0, 0),
    nrf52_zephyr=cv.Version(0, 0, 0),
)


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(NetworkComponent),
            cv.Optional(CONF_ENABLE_IPV4): cv.boolean,
            cv.Optional(CONF_ENABLE_IPV6): cv.All(
                cv.boolean,
                cv.Any(
                    _ENABLE_IPV6_FRAMEWORK_VERSION_VALIDATOR,
                    cv.boolean_false,
                ),
            ),
            cv.Optional(CONF_MIN_IPV6_ADDR_COUNT, default=0): cv.positive_int,
            cv.Optional(CONF_ENABLE_HIGH_PERFORMANCE): cv.All(
                cv.boolean, cv.only_on_esp32
            ),
            cv.Optional(CONF_TCP_SEND_BUFFER): cv.All(
                cv.validate_bytes,
                cv.int_range(min=TCP_SEND_BUFFER_MIN, max=TCP_SEND_BUFFER_MAX),
                cv.only_on_esp32,
            ),
            cv.Optional(CONF_PRIORITY): _validate_priority_list,
            cv.Optional(CONF_CHECK): cv.All(CHECK_SCHEMA, cv.only_on_esp32),
        }
    ),
    _register_provisioning_source,
    _request_high_performance,
    _consume_check_sockets,
)


def _resolve_ip_family(
    config: ConfigType, key: str, family: str, requirers: set[str], default: bool
) -> bool:
    """Resolve `key` to a bool; return True when a component requires the family."""
    if not requirers:
        config.setdefault(key, default)
        return False
    if config.get(key) is False:
        raise cv.Invalid(
            f"{family} is required by {', '.join(sorted(requirers))}, but "
            f"'network: {key}: false' explicitly disables it"
        )
    config[key] = True
    return True


def _final_validate(config: ConfigType) -> None:
    full_config = fv.full_config.get()
    data = _get_data()

    if _resolve_ip_family(
        config, CONF_ENABLE_IPV6, "IPv6", data.require_ipv6, default=False
    ):
        # Turning IPv6 on must not bypass the version gate cv.Any() enforces.
        _ENABLE_IPV6_FRAMEWORK_VERSION_VALIDATOR(True)
    _resolve_ip_family(
        config,
        CONF_ENABLE_IPV4,
        "IPv4",
        data.require_ipv4,
        # Wi-Fi and Ethernet keep IPv4 unless the config turns it off explicitly
        default=not data.request_ipv4_off
        or CONF_WIFI in full_config
        or CONF_ETHERNET in full_config,
    )

    if not config[CONF_ENABLE_IPV4] and not config[CONF_ENABLE_IPV6]:
        raise cv.Invalid(
            "'enable_ipv4: false' requires 'enable_ipv6: true' -- disabling both "
            "leaves no IP stack"
        )

    # Check that every interface named in 'priority' has a corresponding component block.
    priority_list = config.get(CONF_PRIORITY, [])
    for entry in priority_list:
        iface = entry["interface"]
        if iface not in full_config:
            raise cv.Invalid(
                f"'{iface}' is listed in 'network: priority:' but no '{iface}:' "
                f"component is configured",
                [CONF_PRIORITY],
            )

    # The arbitration, the DNS switch and the reported addresses only know the listed
    # interfaces. An unlisted one would still be up, and ESP-IDF's own route
    # priorities could keep the traffic on it while ESPHome reports another one.
    if priority_list:
        listed = {entry["interface"] for entry in priority_list}
        configured = _configured_interfaces(full_config)
        missing = [iface for iface in configured if iface not in listed]
        if CONF_ETHERNET in configured and CONF_WIFI in configured:
            # The ethernet component reports a list that misses either of these two
            missing = [
                iface for iface in missing if iface not in (CONF_ETHERNET, CONF_WIFI)
            ]
        if missing:
            raise cv.Invalid(
                "'network: priority:' must list every configured network "
                f"interface; missing: {', '.join(missing)}",
                [CONF_PRIORITY],
            )

    # Tripwire for future interface types (openthread): the C++ default-route
    # arbitration only knows the netifs of ARBITRATED_NETWORK_TYPES. Extend
    # connected_netif() in network_component.cpp before allowing another type here.
    # Unreachable until VALID_NETWORK_TYPES grows.
    if (
        len(priority_list) > 1
        and (
            unsupported := {e["interface"] for e in priority_list}
            - ARBITRATED_NETWORK_TYPES
        )
        and CORE.is_esp32
    ):
        raise cv.Invalid(
            "Default-route arbitration does not support: "
            f"{', '.join(sorted(unsupported))}",
            [CONF_PRIORITY],
        )

    # The check only steers the default-route arbitration, which exists with more than
    # one listed interface, and its probes are ICMP over IPv4.
    if CONF_CHECK in config:
        if len(priority_list) < 2:
            raise cv.Invalid(
                "'check' needs at least two interfaces in 'network: priority:' "
                "to choose between",
                [CONF_CHECK],
            )
        if not config[CONF_ENABLE_IPV4]:
            raise cv.Invalid(
                "'check' sends ICMP echo requests over IPv4, which "
                "'enable_ipv4: false' turns off",
                [CONF_CHECK],
            )


FINAL_VALIDATE_SCHEMA = _final_validate


@coroutine_with_priority(CoroPriority.NETWORK)
async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_NETWORK")
    enable_ipv6 = config[CONF_ENABLE_IPV6]
    enable_ipv4 = config[CONF_ENABLE_IPV4]

    # Store the user-declared network priority list in CORE.data so that ethernet,
    # wifi and other network components can query it via get_network_priority()
    # during their own to_code phase.
    if CONF_PRIORITY in config:
        priority_list = config[CONF_PRIORITY]
        CORE.data[KEY_NETWORK_PRIORITY] = priority_list
        # The default route and the reported address (network/util.cpp) follow this
        # order; _final_validate() makes sure it names every configured interface.
        cg.add_define(
            "NETWORK_PRIORITY_ORDER",
            cg.RawExpression(
                ", ".join(
                    "esphome::network::NetworkInterface::NETWORK_INTERFACE_"
                    + entry["interface"].upper()
                    for entry in priority_list
                )
            ),
        )
        # mdns and improv_serial order their wifi/ethernet output by this.
        if priority_list[0]["interface"] == "wifi":
            cg.add_define("USE_NETWORK_PRIMARY_INTERFACE_WIFI")

        # With more than one interface, NetworkComponent::loop() arbitrates the
        # default route (ESP-IDF's fixed route_prio values would always favor
        # WiFi). ESP32 only: the arbitration needs esp_netif, which both
        # frameworks build from source.
        # The interface types the arbitration knows are enforced in
        # _final_validate() so a future unsupported type fails as a config error.
        if has_active_interface():
            cg.add_define("USE_NETWORK_DEFAULT_ROUTE")
            # Have lwIP switch to the DNS servers of the netif that owns the
            # default route whenever the arbitration changes it.
            add_idf_sdkconfig_option("CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF", True)
            if CONF_CHECK in config:
                cg.add_define("USE_NETWORK_UPLINK_CHECK")
                # The traffic check's targets, IPv4 addresses in host byte order
                cg.add_define(
                    "NETWORK_UPLINK_CHECK_TARGETS",
                    cg.RawExpression(
                        ", ".join(
                            f"0x{int(target):08X}"
                            for target in config[CONF_CHECK][CONF_TARGETS]
                        )
                    ),
                )

        _LOGGER.info(
            "Network interface priority: %s",
            " > ".join(entry["interface"] for entry in priority_list),
        )

    # `true` is a request like a component's (see _request_high_performance);
    # `false` overrides every lwip request; WiFi driver requests stay
    enable_high_perf = config.get(CONF_ENABLE_HIGH_PERFORMANCE)
    requested = has_high_performance_networking()
    should_enable = enable_high_perf is not False and requested

    # Log when user explicitly disables but a component requested it
    if enable_high_perf is False and requested:
        _LOGGER.info(
            "High performance networking disabled by user configuration (overriding component request)"
        )

    if CORE.is_esp32 and should_enable:
        # Check if PSRAM is guaranteed (set by psram component during final validation)
        psram_guaranteed = psram_is_guaranteed()
        # ESP-IDF ethernet drivers malloc() received frames into internal RAM, so
        # lwip is never sized for PSRAM on an ethernet-only build.
        ethernet_only = configured_interfaces() == {INTERFACE_ETHERNET}

        if psram_guaranteed and not ethernet_only:
            _LOGGER.info(
                "Applying high-performance lwip settings (PSRAM guaranteed): 128KB TCP windows, 512 mailbox sizes"
            )
            # PSRAM is guaranteed - use aggressive settings
            # Higher maximum values are allowed because CONFIG_LWIP_WND_SCALE is set to true
            # CONFIG_LWIP_WND_SCALE can only be enabled if CONFIG_SPIRAM_IGNORE_NOTFOUND isn't set
            # Based on https://github.com/espressif/esp-adf/issues/297#issuecomment-783811702

            # Enable window scaling for much larger TCP windows
            add_idf_sdkconfig_option("CONFIG_LWIP_WND_SCALE", True)
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_RCV_SCALE", 3)

            # Large TCP buffers and windows (requires PSRAM)
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_SND_BUF_DEFAULT", 65534)
            # Smaller than the esp-adf value on purpose: WiFi lends its 512 RX buffers to
            # lwip until the app reads the data or the out-of-order timeout frees it. At
            # about 89 segments per window five busy or paused connections fit, six do not;
            # an out-of-order limit alone does not help, unread data holds buffers too.
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_WND_DEFAULT", 128000)

            # Large mailboxes for high throughput
            add_idf_sdkconfig_option("CONFIG_LWIP_TCPIP_RECVMBOX_SIZE", 512)
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_RECVMBOX_SIZE", 512)

            # TCP connection limits
            add_idf_sdkconfig_option("CONFIG_LWIP_MAX_ACTIVE_TCP", 16)
            add_idf_sdkconfig_option("CONFIG_LWIP_MAX_LISTENING_TCP", 16)

            # TCP optimizations
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_MAXRTX", 12)
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_SYNMAXRTX", 6)
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_MSS", 1436)
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_MSL", 60000)
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_OVERSIZE_MSS", True)
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_QUEUE_OOSEQ", True)
        else:
            # Every queued byte is internal RAM on ethernet and a LAN round trip needs
            # little window; wifi keeps the larger sizes.
            if ethernet_only:
                tcp_window, tcpip_mailbox = TCP_WND_ETHERNET, TCPIP_RECVMBOX_ETHERNET
            else:
                tcp_window, tcpip_mailbox = TCP_WND_OPTIMIZED, TCPIP_RECVMBOX_OPTIMIZED
            _LOGGER.info(
                "Applying optimized lwip settings: %dKB TCP windows, %d entry input mailbox",
                tcp_window // 1000,
                tcpip_mailbox,
            )
            # PSRAM not guaranteed - use more conservative, but still optimized settings
            # Based on https://github.com/espressif/esp-idf/blob/release/v5.4/examples/wifi/iperf/sdkconfig.defaults.esp32
            # The send buffer stays at 65534 on ethernet too: it only fills under outbound
            # load, and bursty senders such as a Bluetooth proxy stall on the IDF default.
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_SND_BUF_DEFAULT", 65534)
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_WND_DEFAULT", tcp_window)
            add_idf_sdkconfig_option("CONFIG_LWIP_TCP_RECVMBOX_SIZE", 64)
            add_idf_sdkconfig_option("CONFIG_LWIP_TCPIP_RECVMBOX_SIZE", tcpip_mailbox)
    elif (
        CORE.is_esp32 and enable_high_perf is not False and has_high_performance_wifi()
    ):
        # Forwarded frames still queue through tcpip_input, so the WiFi-only tier deepens that mailbox too
        add_idf_sdkconfig_option(
            "CONFIG_LWIP_TCPIP_RECVMBOX_SIZE", TCPIP_RECVMBOX_OPTIMIZED
        )

    # After the high performance block so an explicit size wins over the
    # bundle's 65534 (last write wins in the sdkconfig store).
    if (tcp_send_buffer := config.get(CONF_TCP_SEND_BUFFER)) is not None:
        if CORE.is_esp32 and should_enable:
            _LOGGER.info(
                "TCP send buffer set to %d bytes by configuration (overriding high performance value)",
                tcp_send_buffer,
            )
        add_idf_sdkconfig_option("CONFIG_LWIP_TCP_SND_BUF_DEFAULT", tcp_send_buffer)

    if CORE.is_nrf52:
        zephyr_add_prj_conf("NETWORKING", True)
        zephyr_add_prj_conf("NET_IPV4", enable_ipv4)
        zephyr_add_prj_conf("NET_IPV6", enable_ipv6)
        tcp = needs_tcp()
        if not tcp:
            _LOGGER.info(
                "No component registered a TCP socket, so the Zephyr TCP stack is left "
                "out; a component that opens TCP sockets must register them with "
                "socket.consume_sockets"
            )
        zephyr_add_prj_conf("NET_TCP", tcp)
        zephyr_add_prj_conf("NET_UDP", True)
        if tcp:
            # nRF Connect SDK has no legacy mbedtls_md5() for the RFC 6528 ISN generator;
            # without it Zephyr seeds the ISN from sys_rand32_get().
            zephyr_add_prj_conf("NET_TCP_ISN_RFC6528", False)
            # Enlarge the Zephyr network buffer pool for the Thread path.
            # Zephyr's defaults are tiny: NET_BUF_TX_COUNT=16 * NET_BUF_DATA_SIZE=128 is only
            # ~2 KB of TX data -- barely one 1280-byte IPv6 packet once 6LoWPAN fragments it.
            # The ESPHome API entity-sync burst overruns that instantly, so socket writes fail
            # with ENOBUFS ("Buffer full") and the connection is dropped. ESP32 sidesteps this
            # by enlarging the lwIP TCP window (CONFIG_LWIP_TCP_* above); give Zephyr the
            # equivalent headroom, sized to RAM and the Thread 1280-byte MTU (not ESP32's 64 KB).
            zephyr_add_prj_conf("NET_PKT_RX_COUNT", 24)
            zephyr_add_prj_conf("NET_PKT_TX_COUNT", 24)
            zephyr_add_prj_conf("NET_BUF_RX_COUNT", 48)
            zephyr_add_prj_conf("NET_BUF_TX_COUNT", 48)
            # The bounded send window provides flow control so TCP stops queueing past
            # what the buffer pool can hold instead of erroring.
            zephyr_add_prj_conf("NET_TCP_MAX_RECV_WINDOW_SIZE", 2280)
            zephyr_add_prj_conf("NET_TCP_MAX_SEND_WINDOW_SIZE", 2280)

    cg.add_define("USE_NETWORK_IPV6", enable_ipv6)
    if enable_ipv6:
        # Without IPv4 an IPv6 address is the connection, so wait for at least one
        min_count = config[CONF_MIN_IPV6_ADDR_COUNT]
        if not enable_ipv4:
            min_count = max(min_count, 1)
        cg.add_define("USE_NETWORK_MIN_IPV6_ADDR_COUNT", min_count)
    if CORE.is_esp32:
        add_idf_sdkconfig_option("CONFIG_LWIP_IPV6", enable_ipv6)
        add_idf_sdkconfig_option("CONFIG_LWIP_IPV6_AUTOCONFIG", enable_ipv6)
    elif enable_ipv6:
        cg.add_build_flag("-DCONFIG_LWIP_IPV6")
        cg.add_build_flag("-DCONFIG_LWIP_IPV6_AUTOCONFIG")
        if CORE.is_bk72xx:
            cg.add_build_flag("-DCONFIG_IPV6")
        if CORE.is_esp8266:
            cg.add_build_flag("-DPIO_FRAMEWORK_ARDUINO_LWIP2_IPV6_LOW_MEMORY")
        if CORE.is_rp2:
            cg.add_build_flag("-DPIO_FRAMEWORK_ARDUINO_ENABLE_IPV6")

    cg.add_define("USE_NETWORK_IPV4", enable_ipv4)
    if CORE.is_esp32:
        add_idf_sdkconfig_option("CONFIG_LWIP_IPV4", enable_ipv4)
        # DNS over RDNSS or stateless DHCPv6 is for IPv6-only Wi-Fi and Ethernet; leave
        # other IPv4-less builds (OpenThread) on the sdkconfig they already build with.
        if not enable_ipv4 and CORE.has_at_least_one_component(
            CONF_WIFI, CONF_ETHERNET
        ):
            add_idf_sdkconfig_option("CONFIG_LWIP_IPV6_RDNSS_MAX_DNS_SERVERS", 2)
            add_idf_sdkconfig_option("CONFIG_LWIP_IPV6_DHCP6", True)

    # Pvariable creation lives in a separate coroutine at NETWORK_SERVICES so it
    # emits after wifi/ethernet at COMMUNICATION. This keeps compile-time config
    # (above) separate from C++ object lifecycle and allows wiring in interface
    # pointers via get_variable().
    if CORE.is_esp32:
        CORE.add_job(network_component_to_code, config)


@coroutine_with_priority(CoroPriority.NETWORK_SERVICES)
async def network_component_to_code(config: ConfigType) -> None:
    var = await cg.new_component(config)
    if check := config.get(CONF_CHECK):
        cg.add(
            var.set_uplink_check(
                check[CONF_INTERVAL],
                check[CONF_TIMEOUT],
                check[CONF_FAILURES],
                check[CONF_SUCCESSES],
            )
        )

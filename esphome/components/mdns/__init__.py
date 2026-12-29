import esphome.codegen as cg
from esphome.components.const import CONF_BORDER_ROUTER
from esphome.components.esp32 import (
    XTENSA_VARIANTS,
    add_idf_component,
    add_idf_sdkconfig_option,
    get_esp32_variant,
    is_idf_sdkconfig_option_enabled,
    set_idf_sdkconfig_default,
    set_idf_task_stack_default,
    uses_picolibc,
)
from esphome.components.network import (
    INTERFACE_ETHERNET,
    INTERFACE_WIFI_AP,
    INTERFACE_WIFI_STA,
    configured_interfaces,
)
from esphome.config_helpers import filter_source_files_from_platform, get_logger_level
import esphome.config_validation as cv
from esphome.const import (
    CONF_API,
    CONF_DISABLED,
    CONF_ETHERNET,
    CONF_ID,
    CONF_OPENTHREAD,
    CONF_PORT,
    CONF_PROTOCOL,
    CONF_SERVICE,
    CONF_SERVICES,
    CONF_WIFI,
    PlatformFramework,
)
from esphome.core import CORE, Lambda, coroutine_with_priority
from esphome.coroutine import CoroPriority
from esphome.cpp_generator import LambdaExpression
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@esphome/core"]
DEPENDENCIES = ["network"]
DOMAIN = "mdns"

# Components that create mDNS services at runtime
# IMPORTANT: If you add a new component here, you must also update the corresponding
# #ifdef blocks in mdns_component.cpp compile_records_() method
COMPONENTS_WITH_MDNS_SERVICES = ("api", "prometheus", "sendspin", "web_server")

mdns_ns = cg.esphome_ns.namespace("mdns")
MDNSComponent = mdns_ns.class_("MDNSComponent", cg.Component)
MDNSTXTRecord = mdns_ns.struct("MDNSTXTRecord")
MDNSService = mdns_ns.struct("MDNSService")


def _remove_id_if_disabled(value: ConfigType) -> ConfigType:
    value = value.copy()
    if value[CONF_DISABLED]:
        value.pop(CONF_ID)
    return value


CONF_TXT = "txt"

SERVICE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_SERVICE): cv.string,
        cv.Required(CONF_PROTOCOL): cv.string,
        cv.Optional(CONF_PORT, default=0): cv.templatable(cv.Any(0, cv.port)),
        cv.Optional(CONF_TXT, default={}): {cv.string: cv.templatable(cv.string)},
    }
)


def _consume_mdns_sockets(config: ConfigType) -> ConfigType:
    """Register socket needs for mDNS component."""
    if config.get(CONF_DISABLED):
        return config

    from esphome.components import socket

    # mDNS needs 2 sockets (IPv4 + IPv6 multicast)
    socket.consume_sockets(2, "mdns", socket.SocketType.UDP)(config)
    return config


def _require_network_interface(config: ConfigType) -> None:
    """Require a network interface for mDNS on Arduino/LEAmDNS platforms.

    On ESP8266 and RP2040 the C++ implementation needs at least one IP state
    listener (WiFi on ESP8266; WiFi or Ethernet on RP2040) to arm its polling
    window. Reject at config time rather than silently producing a component
    that never initializes.
    """
    if config.get(CONF_DISABLED) or not (CORE.is_esp8266 or CORE.is_rp2):
        return
    full_config = fv.full_config.get()
    has_wifi = "wifi" in full_config
    has_ethernet = CORE.is_rp2 and "ethernet" in full_config
    if not (has_wifi or has_ethernet):
        options = "'wifi'" if CORE.is_esp8266 else "'wifi' or 'ethernet'"
        raise cv.Invalid(
            "mdns on this platform requires a network interface — "
            f"add a {options} component to your configuration."
        )


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(MDNSComponent),
            cv.Optional(CONF_DISABLED, default=False): cv.boolean,
            cv.Optional(CONF_SERVICES, default=[]): cv.ensure_list(SERVICE_SCHEMA),
        }
    ),
    _remove_id_if_disabled,
    _consume_mdns_sockets,
)


FINAL_VALIDATE_SCHEMA = _require_network_interface


def mdns_txt_record(key: str, value: str) -> cg.RawExpression:
    """Create a mDNS TXT record.

    Public API for external components. Do not remove.

    Args:
        key: The TXT record key
        value: The TXT record value (static string only)

    Returns:
        A RawExpression representing a MDNSTXTRecord struct
    """
    return cg.RawExpression(
        f"{{MDNS_STR({cg.safe_exp(key)}), MDNS_STR({cg.safe_exp(value)})}}"
    )


async def _mdns_txt_record_templated(
    mdns_comp: cg.MockObj, key: str, value: Lambda | str
) -> cg.RawExpression:
    """Create a mDNS TXT record with support for templated values.

    Internal helper function.

    Args:
        mdns_comp: The MDNSComponent instance (from cg.get_variable())
        key: The TXT record key
        value: The TXT record value (can be a static string or a lambda template)

    Returns:
        A RawExpression representing a MDNSTXTRecord struct
    """
    if not cg.is_template(value):
        # It's a static string - use directly in flash, no need to store in vector
        return mdns_txt_record(key, value)
    # It's a lambda - evaluate and store using helper
    templated_value = await cg.templatable(value, [], cg.std_string)
    safe_key = cg.safe_exp(key)
    dynamic_call = f"{mdns_comp}->add_dynamic_txt_value(({templated_value})())"
    return cg.RawExpression(f"{{MDNS_STR({safe_key}), MDNS_STR({dynamic_call})}}")


def mdns_service(
    service: str, proto: str, port: int, txt_records: list[cg.RawExpression]
) -> cg.StructInitializer:
    """Create a mDNS service.

    Public API for external components. Do not remove.

    Args:
        service: Service name (e.g., "_http")
        proto: Protocol (e.g., "_tcp" or "_udp")
        port: Port number
        txt_records: List of MDNSTXTRecord expressions

    Returns:
        A StructInitializer representing a MDNSService struct
    """
    # Wrap port in a stateless lambda for TemplatableFn storage.
    # Can't use cg.templatable() here because this is a sync function.
    if not isinstance(port, LambdaExpression):
        port = LambdaExpression(
            f"return {cg.safe_exp(port)};", [], capture="", return_type=cg.uint16
        )
    return cg.StructInitializer(
        MDNSService,
        ("service_type", cg.RawExpression(f"MDNS_STR({cg.safe_exp(service)})")),
        ("proto", cg.RawExpression(f"MDNS_STR({cg.safe_exp(proto)})")),
        ("port", port),
        ("txt_records", txt_records),
    )


def enable_mdns_storage() -> None:
    """Enable persistent storage of mDNS services in the MDNSComponent.

    Called by external components (like OpenThread) that need access to
    services after setup() completes via get_services().

    Public API for external components. Do not remove.
    """
    cg.add_define("USE_MDNS_STORE_SERVICES")


def _openthread_srp_registers_services() -> bool:
    """Without border_router, the OpenThread SRP client registers the services instead of mDNS."""
    openthread_config = CORE.config.get(CONF_OPENTHREAD)
    return openthread_config is not None and CONF_BORDER_ROUTER not in openthread_config


def request_service_enable_disable() -> bool:
    """Request MDNSComponent::set_service_enabled() support.

    ESP32 only, not with the OpenThread SRP client. Returns True when the
    USE_MDNS_SUPPORTS_ENABLE_DISABLE define was added; guard C++ usage with it.

    Public API for external components. Do not remove.
    """
    mdns_config = CORE.config.get(DOMAIN)
    if (
        mdns_config is None
        or mdns_config[CONF_DISABLED]
        or not CORE.is_esp32
        or _openthread_srp_registers_services()
    ):
        return False
    cg.add_define("USE_MDNS_SUPPORTS_ENABLE_DISABLE")
    # Services must stay stored so a disabled service can be re-registered
    enable_mdns_storage()
    return True


@coroutine_with_priority(CoroPriority.FINAL)
async def _set_task_stack_size() -> None:
    """Default the mDNS task stack; at FINAL the compiler optimization level is known."""
    if (
        uses_picolibc()
        and get_esp32_variant() not in XTENSA_VARIANTS
        and is_idf_sdkconfig_option_enabled("CONFIG_COMPILER_OPTIMIZATION_SIZE")
    ):
        # Measured peak 1,740 B, deepest compiled path 1,984 B. Xtensa reaches 2,320 B, RISC-V
        # without optimization 2,732 B.
        set_idf_sdkconfig_default("CONFIG_MDNS_TASK_STACK_SIZE", 3072)
    else:
        # mdns's Kconfig default
        set_idf_task_stack_default("CONFIG_MDNS_TASK_STACK_SIZE", 4096)


@coroutine_with_priority(CoroPriority.NETWORK_SERVICES)
async def to_code(config: ConfigType) -> None:
    if config[CONF_DISABLED] is True:
        return

    if CORE.using_arduino:
        if CORE.is_esp8266:
            cg.add_library("ESP8266mDNS", None)
            # No MDNS global in the build; mdns_esp8266.cpp owns a guarded MDNSResponder
            cg.add_build_flag("-DNO_GLOBAL_MDNS")
        elif CORE.is_rp2:
            cg.add_library("LEAmDNS", None)

        # Subscribe to the network IP state listener(s) so MDNS.update() is only
        # scheduled during the probe+announce phase. One handler serves both.
        if CORE.is_esp8266 or CORE.is_rp2:
            if "wifi" in CORE.config:
                from esphome.components import wifi

                wifi.request_ip_state_listener()
            if CORE.is_rp2 and "ethernet" in CORE.config:
                from esphome.components import ethernet

                ethernet.request_ip_state_listener()

    if CORE.is_esp32:
        add_idf_component(name="espressif/mdns", ref="1.16.1")
        # ESPHome only advertises; the browse APIs are unused
        add_idf_sdkconfig_option("CONFIG_MDNS_ENABLE_BROWSE", False)
        # The mdns console CLI is never used by ESPHome
        add_idf_sdkconfig_option("CONFIG_MDNS_ENABLE_CONSOLE_CLI", False)
        # Each predefined interface takes one of the MDNS_MAX_INTERFACES slots that size
        # static arrays; keep only those the config brings up (without WiFi, mdns then
        # builds without the WiFi stack)
        interfaces = configured_interfaces()
        add_idf_sdkconfig_option(
            "CONFIG_MDNS_PREDEF_NETIF_STA", INTERFACE_WIFI_STA in interfaces
        )
        add_idf_sdkconfig_option(
            "CONFIG_MDNS_PREDEF_NETIF_AP", INTERFACE_WIFI_AP in interfaces
        )
        add_idf_sdkconfig_option(
            "CONFIG_MDNS_PREDEF_NETIF_ETH", INTERFACE_ETHERNET in interfaces
        )
        # At least one slot: an OpenThread-only config has no predefined interface
        add_idf_sdkconfig_option("CONFIG_MDNS_MAX_INTERFACES", max(1, len(interfaces)))
        CORE.add_job(_set_task_stack_size)

    cg.add_define("USE_MDNS")

    # Calculate compile-time service count
    service_count = sum(
        1 for key in COMPONENTS_WITH_MDNS_SERVICES if key in CORE.config
    ) + len(config[CONF_SERVICES])

    if config[CONF_SERVICES]:
        cg.add_define("USE_MDNS_EXTRA_SERVICES")
        # Extra services need to be stored persistently
        enable_mdns_storage()

    # Ensure at least 1 service (fallback service)
    cg.add_define("MDNS_SERVICE_COUNT", max(1, service_count))

    # Calculate compile-time dynamic TXT value count
    # Dynamic values are those that cannot be stored in flash at compile time
    # Note: MAC address is now stored in a fixed char[13] buffer, not dynamic storage
    dynamic_txt_count = 0
    # User-provided templatable TXT values (only lambdas, not static strings)
    dynamic_txt_count += sum(
        1
        for service in config[CONF_SERVICES]
        for txt_value in service[CONF_TXT].values()
        if cg.is_template(txt_value)
    )

    # Only add define if we actually need dynamic storage
    if dynamic_txt_count > 0:
        cg.add_define("USE_MDNS_DYNAMIC_TXT")
        cg.add_define("MDNS_DYNAMIC_TXT_COUNT", dynamic_txt_count)

    # Enable storage if verbose logging is enabled (for dump_config)
    if get_logger_level() in ("VERBOSE", "VERY_VERBOSE"):
        enable_mdns_storage()

    var = await cg.new_component(config)

    # With both wifi and ethernet, the _esphomelib "network" TXT value follows the
    # connected interface. The OpenThread SRP client registers the services once,
    # so it keeps the fixed value.
    if (
        CONF_API in CORE.config
        and CONF_WIFI in CORE.config
        and CONF_ETHERNET in CORE.config
        and not _openthread_srp_registers_services()
    ):
        from esphome.components import network

        cg.add_define("USE_MDNS_DYNAMIC_NETWORK_TXT")
        # Where the network component tracks the default route (ESP32), follow
        # it; otherwise mdns checks the connected interface every second.
        if (
            network_component := await network.request_active_interface_listener()
        ) is not None:
            cg.add_define("USE_MDNS_ACTIVE_INTERFACE_LISTENER")
            cg.add(var.follow_active_interface(network_component))

    for service in config[CONF_SERVICES]:
        txt_records = [
            await _mdns_txt_record_templated(var, txt_key, txt_value)
            for txt_key, txt_value in service[CONF_TXT].items()
        ]

        exp = mdns_service(
            service[CONF_SERVICE],
            service[CONF_PROTOCOL],
            await cg.templatable(service[CONF_PORT], [], cg.uint16),
            txt_records,
        )

        cg.add(var.add_extra_service(exp))


FILTER_SOURCE_FILES = filter_source_files_from_platform(
    {
        "mdns_esp32.cpp": {
            PlatformFramework.ESP32_ARDUINO,
            PlatformFramework.ESP32_IDF,
        },
        "mdns_esp8266.cpp": {PlatformFramework.ESP8266_ARDUINO},
        "mdns_host.cpp": {PlatformFramework.HOST_NATIVE},
        "mdns_rp2.cpp": {PlatformFramework.RP2_ARDUINO},
        "mdns_libretiny.cpp": {
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
        "mdns_zephyr.cpp": {PlatformFramework.NRF52_ZEPHYR},
    }
)

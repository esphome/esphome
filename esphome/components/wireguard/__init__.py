import ipaddress
import re

from esphome import automation
import esphome.codegen as cg
from esphome.components import network, time
from esphome.components.esp32 import CORE, add_idf_component, add_idf_sdkconfig_option
from esphome.components.noise import LIBSODIUM_VERSION, use_registry_libsodium
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_ID,
    CONF_REBOOT_TIMEOUT,
    CONF_TIME_ID,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_LN882X,
    PLATFORM_RTL87XX,
)

# Keep in sync with platformio.ini and esphome/idf_component.yml.
WIREGUARD_VERSION = "0.5.0"

CONF_NETMASK = "netmask"
CONF_PRIVATE_KEY = "private_key"
CONF_PEER_ENDPOINT = "peer_endpoint"
CONF_PEER_PUBLIC_KEY = "peer_public_key"
CONF_PEER_PORT = "peer_port"
CONF_PEER_PRESHARED_KEY = "peer_preshared_key"
CONF_PEER_ALLOWED_IPS = "peer_allowed_ips"
CONF_PEER_PERSISTENT_KEEPALIVE = "peer_persistent_keepalive"
CONF_REQUIRE_CONNECTION_TO_PROCEED = "require_connection_to_proceed"

CONF_WIREGUARD_ID = "wireguard_id"

DEPENDENCIES = ["time"]
CODEOWNERS = ["@lhoracek", "@droscy", "@thomas0bernard"]
DOMAIN = "wireguard"

# The key validation regex has been described by Jason Donenfeld himself
# url: https://lists.zx2c4.com/pipermail/wireguard/2020-December/006222.html
_WG_KEY_REGEX = re.compile(r"^[A-Za-z0-9+/]{42}[AEIMQUYcgkosw480]=$")

wireguard_ns = cg.esphome_ns.namespace("wireguard")
Wireguard = wireguard_ns.class_("Wireguard", cg.Component, cg.PollingComponent)
AllowedIP = wireguard_ns.struct("AllowedIP")


def _wireguard_key(value):
    if _WG_KEY_REGEX.match(cv.string(value)) is not None:
        return value
    raise cv.Invalid(f"Invalid WireGuard key: {value}")


def _cidr_network(value):
    try:
        ipaddress.ip_network(value, strict=False)
    except ValueError as err:
        raise cv.Invalid(f"Invalid network in CIDR notation: {err}") from err
    return value


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(Wireguard),
            cv.GenerateID(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
            cv.Required(CONF_ADDRESS): cv.ipv4address,
            cv.Optional(CONF_NETMASK, default="255.255.255.255"): cv.ipv4address,
            cv.Required(CONF_PRIVATE_KEY): cv.sensitive(_wireguard_key),
            cv.Required(CONF_PEER_ENDPOINT): cv.string,
            cv.Required(CONF_PEER_PUBLIC_KEY): _wireguard_key,
            cv.Optional(CONF_PEER_PORT, default=51820): cv.port,
            cv.Optional(CONF_PEER_PRESHARED_KEY): cv.sensitive(_wireguard_key),
            cv.Optional(CONF_PEER_ALLOWED_IPS, default=["0.0.0.0/0"]): cv.ensure_list(
                _cidr_network
            ),
            cv.Optional(
                CONF_PEER_PERSISTENT_KEEPALIVE, default="0s"
            ): cv.uint16_seconds(),
            cv.Optional(
                CONF_REBOOT_TIMEOUT, default="15min"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_REQUIRE_CONNECTION_TO_PROCEED, default=False): cv.boolean,
        }
    ).extend(cv.polling_component_schema("10s")),
    cv.only_on(
        [
            PLATFORM_ESP32,
            PLATFORM_ESP8266,
            PLATFORM_BK72XX,
            PLATFORM_RTL87XX,
            PLATFORM_LN882X,
        ]
    ),
    network.require_ipv4("wireguard"),
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])

    cg.add_define("USE_WIREGUARD")

    cg.add(var.set_address(str(config[CONF_ADDRESS])))
    cg.add(var.set_netmask(str(config[CONF_NETMASK])))
    cg.add(var.set_private_key(config[CONF_PRIVATE_KEY]))
    cg.add(var.set_peer_endpoint(config[CONF_PEER_ENDPOINT]))
    cg.add(var.set_peer_public_key(config[CONF_PEER_PUBLIC_KEY]))
    cg.add(var.set_peer_port(config[CONF_PEER_PORT]))
    cg.add(var.set_keepalive(config[CONF_PEER_PERSISTENT_KEEPALIVE]))
    cg.add(var.set_reboot_timeout(config[CONF_REBOOT_TIMEOUT]))

    cg.add_optional(var.set_preshared_key, config.get(CONF_PEER_PRESHARED_KEY))

    allowed_ips = list(
        ipaddress.collapse_addresses(
            [
                ipaddress.ip_network(ip, strict=False)
                for ip in config[CONF_PEER_ALLOWED_IPS]
            ]
        )
    )

    # Shared flash table ended by an empty entry, so the component stores only a pointer.
    entries = [
        cg.StructInitializer(
            AllowedIP,
            ("ip", str(ip.network_address)),
            ("netmask", str(ip.netmask)),
        )
        for ip in allowed_ips
    ]
    end = cg.StructInitializer(AllowedIP, ("ip", cg.nullptr), ("netmask", cg.nullptr))
    cg.add(
        var.set_allowed_ips(
            cg.shared_progmem_array("wireguard_allowed_ips", AllowedIP, [*entries, end])
        )
    )

    await cg.add_variable(var.set_srctime, config[CONF_TIME_ID])

    if config[CONF_REQUIRE_CONNECTION_TO_PROCEED]:
        cg.add(var.disable_auto_proceed())

    # Where the network component arbitrates the default route (ESP32 with more
    # than one interface in network: priority:), send a keepalive when it moves
    # so the peer learns the new source address without waiting for the interval.
    if await network.register_active_interface_listener(var):
        cg.add_define("USE_WIREGUARD_ACTIVE_INTERFACE_LISTENER")

    # Workaround for crash on IDF 5+
    # See https://github.com/trombik/esp_wireguard/issues/33#issuecomment-1568503651
    if CORE.is_esp32:
        add_idf_sdkconfig_option("CONFIG_LWIP_PPP_SUPPORT", True)

    # This flag is added here because the wireguard library statically
    # set the size of its allowed_ips list at compile time using this value;
    # the '+1' modifier is relative to the device's own address that will
    # be automatically added to the provided list.
    cg.add_build_flag(f"-DCONFIG_WIREGUARD_MAX_SRC_IPS={len(allowed_ips) + 1}")
    # Same rule as noise, so every libsodium consumer shares one copy
    if use_registry_libsodium():
        add_idf_component(name="esphome/wireguard", ref=WIREGUARD_VERSION)
        add_idf_component(name="esphome/libsodium", ref=LIBSODIUM_VERSION)
    else:
        cg.add_library("esphome/wireguard", WIREGUARD_VERSION)

    await cg.register_component(var, config)


WIREGUARD_AUTOMATION_SCHEMA = cv.Schema({cv.GenerateID(): cv.use_id(Wireguard)})

automation.register_apply_condition(
    "wireguard.peer_online", WIREGUARD_AUTOMATION_SCHEMA, "is_peer_up()"
)
automation.register_apply_condition(
    "wireguard.enabled", WIREGUARD_AUTOMATION_SCHEMA, "is_enabled()"
)
automation.register_apply_action(
    "wireguard.enable", WIREGUARD_AUTOMATION_SCHEMA, automation.ApplyCall("enable()")
)
automation.register_apply_action(
    "wireguard.disable", WIREGUARD_AUTOMATION_SCHEMA, automation.ApplyCall("disable()")
)

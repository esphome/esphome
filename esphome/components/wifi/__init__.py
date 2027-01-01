from dataclasses import dataclass
from ipaddress import IPv4Address
import logging
import math
from typing import Any

from esphome import automation, preferences
import esphome.codegen as cg
from esphome.components.const import CONF_ENABLED, CONF_MODEM, CONF_USE_PSRAM
from esphome.components.esp32 import (
    add_idf_sdkconfig_option,
    const,
    get_esp32_variant,
    idf_version,
    only_on_variant,
    request_wifi,
    require_idf_version,
    require_mbedtls_tls,
    require_mbedtls_tls_extras,
    set_idf_sdkconfig_default,
)
from esphome.components.network import (
    add_use_address,
    get_network_priority,
    has_high_performance_wifi,
    require_high_performance_wifi,
    require_ipv4,
)
from esphome.components.psram import is_guaranteed as psram_is_guaranteed
from esphome.config_helpers import filter_source_files_from_platform
import esphome.config_validation as cv
from esphome.const import (
    CONF_AP,
    CONF_BSSID,
    CONF_CERTIFICATE,
    CONF_CERTIFICATE_AUTHORITY,
    CONF_CHANNEL,
    CONF_CHANNELS,
    CONF_DNS1,
    CONF_DNS2,
    CONF_DOMAIN,
    CONF_EAP,
    CONF_ENABLE_BTM,
    CONF_ENABLE_ON_BOOT,
    CONF_ENABLE_RRM,
    CONF_ETHERNET,
    CONF_FAST_CONNECT,
    CONF_GATEWAY,
    CONF_HIDDEN,
    CONF_ID,
    CONF_IDENTITY,
    CONF_KEY,
    CONF_MANUAL_IP,
    CONF_NETWORKS,
    CONF_ON_CONNECT,
    CONF_ON_DISCONNECT,
    CONF_ON_ERROR,
    CONF_OUTPUT_POWER,
    CONF_PASSWORD,
    CONF_POWER_SAVE_MODE,
    CONF_PRIORITY,
    CONF_REBOOT_TIMEOUT,
    CONF_SSID,
    CONF_STATIC_IP,
    CONF_STORAGE,
    CONF_SUBNET,
    CONF_TIMEOUT,
    CONF_TTLS_PHASE_2,
    CONF_USE_ADDRESS,
    CONF_USERNAME,
    PLACEHOLDER_WIFI_SSID,
    Platform,
    PlatformFramework,
)
from esphome.core import (
    CORE,
    CoroPriority,
    EsphomeError,
    HexInt,
    core_data_accessor,
    coroutine_with_priority,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import wpa2_eap

_LOGGER = logging.getLogger(__name__)

DOMAIN = "wifi"


def AUTO_LOAD() -> list[str]:
    return ["network", "esp32_wifi"] if CORE.is_esp32 else ["network"]


NO_WIFI_VARIANTS = const.NO_WIFI_VARIANTS


# Defined in esp32.const so esp32 can use it without importing wifi; kept here
# for device-builder, which imports it from wifi.
variant_has_wifi = const.variant_has_wifi


_WIFI_FIRST_PLATFORMS: frozenset[str] = frozenset(
    {
        Platform.ESP8266,
        Platform.BK72XX,
        Platform.RTL87XX,
        Platform.LN882X,
        # Legacy umbrella key for the LibreTiny families (bk72xx /
        # rtl87xx / ln882x); still produced by older configs that
        # haven't migrated to the per-family keys.
        Platform.LIBRETINY_OLDSTYLE,
    }
)


def has_native_wifi(
    *, platform: str, board: str | None = None, variant: str | None = None
) -> bool:
    """Return True when the given platform/board/variant has native WiFi.

    Single dispatch entry point for tooling that needs to decide
    whether emitting a ``wifi:`` block produces a compilable
    config. Caller passes whichever platform-relevant fields they
    have (``variant`` for ESP32, ``board`` for RP2040), and this
    function routes to the right per-platform check internally.

    Allowlist-based: unknown / Wi-Fi-less platforms (``host``,
    ``nrf52``) return False so a future platform added to ESPHome
    fails closed in external tooling rather than silently emitting
    a ``wifi:`` block the new platform's component would reject.

    Used by device-builder (esphome/device-builder)'s basic-setup
    wizard. Centralised here so callers don't have to special-case
    each platform — as ESPHome adds new platforms, this dispatcher
    is the one place to teach them about Wi-Fi capability.
    """
    if platform == Platform.ESP32:
        return variant_has_wifi(variant) if variant else True
    if platform == Platform.RP2:
        from esphome.components.rp2 import board_id_has_wifi

        return board_id_has_wifi(board) if board else True
    return platform in _WIFI_FIRST_PLATFORMS


CONF_SAVE = "save"
CONF_BAND_MODE = "band_mode"
CONF_DEVICE_INFO = "device_info"
CONF_DPP = "dpp"
CONF_ENABLE_SAE_PK = "enable_sae_pk"
CONF_USE_COPROCESSOR = "use_coprocessor"
CONF_MIN_AUTH_MODE = "min_auth_mode"
CONF_ON_AP_START = "on_ap_start"
CONF_ON_AP_STOP = "on_ap_stop"
CONF_ON_DPP_URI = "on_dpp_uri"
CONF_PHY_MODE = "phy_mode"
CONF_POST_CONNECT_ROAMING = "post_connect_roaming"
CONF_PRIVATE_KEY = "private_key"
CONF_AP_MODE = "ap_mode"
CONF_DNS_SERVERS = "dns_servers"

# Maximum number of WiFi networks that can be configured
# Limited to 127 because selected_sta_index_ is int8_t in C++
MAX_WIFI_NETWORKS = 127

# Default AP timeout - allows sufficient time to try all BSSIDs during initial connection
# After AP starts, WiFi scanning is skipped to avoid disrupting the AP, so we only
# get best-effort connection attempts. Longer timeout ensures we exhaust all options
# before falling back to AP mode. Aligned with improv wifi_timeout default.
DEFAULT_AP_TIMEOUT = "90s"
DEFAULT_AP_TIMEOUT_PERIOD = cv.time_period(DEFAULT_AP_TIMEOUT)
DEFAULT_REBOOT_TIMEOUT = "15min"
# Both defaults also match the C++ initializers in wifi_component.h; codegen skips
# the setter when the config equals them.

# Similar to AP timeout, but reduced to allow repetitive enrollment attempts
# in the case of failure. Does not affect AP or scanning.
DEFAULT_DPP_TIMEOUT = "1min"
DEFAULT_DPP_CHANNEL = 6

wifi_ns = cg.esphome_ns.namespace("wifi")
EAPAuth = wifi_ns.struct("EAPAuth")
WiFiComponent = wifi_ns.class_("WiFiComponent", cg.Component)
WiFiAP = wifi_ns.struct("WiFiAP")

WiFiPowerSaveMode = wifi_ns.enum("WiFiPowerSaveMode")
WIFI_POWER_SAVE_MODES = WiFiPowerSaveMode.options(
    "NONE", "LIGHT", "HIGH", prefix="WIFI_POWER_SAVE_"
)

# Variants whose soc_caps.h defines SOC_WIFI_SUPPORT_5G
WIFI_5GHZ_VARIANTS = [const.VARIANT_ESP32C5]

WiFiBandMode = cg.global_ns.enum("wifi_band_mode_t")
WIFI_BAND_MODES = {
    "AUTO": WiFiBandMode.WIFI_BAND_MODE_AUTO,
    "2.4GHZ": WiFiBandMode.WIFI_BAND_MODE_2G_ONLY,
    "5GHZ": WiFiBandMode.WIFI_BAND_MODE_5G_ONLY,
}

WifiMinAuthMode = wifi_ns.enum("WifiMinAuthMode")
WIFI_MIN_AUTH_MODES = WifiMinAuthMode.options(
    "WPA", "WPA2", "WPA3", prefix="WIFI_MIN_AUTH_MODE_"
)
VALIDATE_WIFI_MIN_AUTH_MODE = cv.enum(WIFI_MIN_AUTH_MODES, upper=True)

WiFi8266PhyMode = wifi_ns.enum("WiFi8266PhyMode")
WIFI_8266_PHY_MODES = WiFi8266PhyMode.options(
    "AUTO", "11B", "11G", "11N", prefix="WIFI_8266_PHY_MODE_"
)

WIFI_AP_MODE_FALLBACK = "FALLBACK"
WIFI_AP_MODE_ALWAYS_ON = "ALWAYS_ON"
WIFI_AP_MODE_WISP = "WISP"


def _validate_ap_mode(value: str) -> str:
    value = cv.one_of(
        WIFI_AP_MODE_FALLBACK, WIFI_AP_MODE_ALWAYS_ON, WIFI_AP_MODE_WISP, upper=True
    )(value)
    if value != WIFI_AP_MODE_FALLBACK:
        # The AP next to the station is part of the ESP32 backend, on both of its frameworks
        cv.only_on_esp32(value)
    return value


def _validate_dns_servers(value: list) -> list:
    if any(ip.is_unspecified for ip in value):
        raise cv.Invalid("0.0.0.0 is not a DNS server the access point can offer")
    if len(value) > 1:
        require_idf_version(cv.Version(6, 0, 0), "A second DNS server")(value)
    return value


WiFiConfigureAction = wifi_ns.class_(
    "WiFiConfigureAction", automation.Action, cg.Component
)


# The supplicant parses the bootstrapping key as a DER encoded P-256 private key in hex; these wrap the
# 32 byte key the way the ESP-IDF enrollee example does
DPP_KEY_DER_PREFIX = "30310201010420"
DPP_KEY_DER_SUFFIX = "a00a06082a8648ce3d030107"


def _validate_dpp_private_key(value: object) -> str:
    """The key is 32 bytes written as 64 hexadecimal characters."""
    value = cv.string_strict(value)
    if len(value) != 64 or any(c not in "0123456789abcdefABCDEF" for c in value):
        raise cv.Invalid(
            "private_key must be 32 bytes written as 64 hexadecimal characters"
        )
    return value.lower()


def _validate_dpp_device_info(value: object) -> str:
    """The supplicant puts the text on a space separated command line and reads it up to the next space."""
    value = cv.string_strict(value)
    if any(c.isspace() for c in value):
        raise cv.Invalid("device_info cannot contain whitespace")
    return value


def validate_password(value):
    value = cv.string_strict(value)
    if not value:
        return value
    if len(value) < 8:
        raise cv.Invalid("WPA password must be at least 8 characters long")
    if len(value) > 64:
        raise cv.Invalid("WPA password must be at most 64 characters long")
    return value


def validate_channel(value):
    value = cv.positive_int(value)
    if value < 1:
        raise cv.Invalid("Minimum WiFi channel is 1")
    if value > 14:
        raise cv.Invalid("Maximum WiFi channel is 14")
    return value


AP_MANUAL_IP_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_STATIC_IP): cv.ipv4address,
        cv.Required(CONF_GATEWAY): cv.ipv4address,
        cv.Required(CONF_SUBNET): cv.ipv4address,
    }
)

STA_MANUAL_IP_SCHEMA = cv.All(
    AP_MANUAL_IP_SCHEMA.extend(
        {
            cv.Optional(CONF_DNS1, default="0.0.0.0"): cv.ipv4address,
            cv.Optional(CONF_DNS2, default="0.0.0.0"): cv.ipv4address,
        }
    ),
    require_ipv4(DOMAIN, CONF_MANUAL_IP),
)

TTLS_PHASE_2 = {
    "pap": cg.global_ns.ESP_EAP_TTLS_PHASE2_PAP,
    "chap": cg.global_ns.ESP_EAP_TTLS_PHASE2_CHAP,
    "mschap": cg.global_ns.ESP_EAP_TTLS_PHASE2_MSCHAP,
    "mschapv2": cg.global_ns.ESP_EAP_TTLS_PHASE2_MSCHAPV2,
    "eap": cg.global_ns.ESP_EAP_TTLS_PHASE2_EAP,
}

EAP_AUTH_SCHEMA = cv.All(
    cv.only_on([Platform.ESP32, Platform.ESP8266]),
    cv.Schema(
        {
            cv.Optional(CONF_IDENTITY): cv.string_strict,
            cv.Optional(CONF_USERNAME): cv.string_strict,
            cv.Optional(CONF_PASSWORD): cv.sensitive(cv.string_strict),
            cv.Optional(CONF_CERTIFICATE_AUTHORITY): wpa2_eap.validate_certificate,
            cv.SplitDefault(CONF_TTLS_PHASE_2, esp32="mschapv2"): cv.All(
                cv.enum(TTLS_PHASE_2), cv.only_on_esp32
            ),
            cv.Inclusive(
                CONF_CERTIFICATE, "certificate_and_key"
            ): wpa2_eap.validate_certificate,
            # Only validate as file first because we need the password to load it
            # Actual validation happens in validate_eap.
            cv.Inclusive(CONF_KEY, "certificate_and_key"): cv.file_,
        }
    ),
    wpa2_eap.validate_eap,
    cv.has_at_least_one_key(CONF_IDENTITY, CONF_CERTIFICATE),
)

# Wi-Fi Easy Connect (DPP) enrollee; the ESP-IDF supplicant supports the QR code method
DPP_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_PRIVATE_KEY): cv.sensitive(_validate_dpp_private_key),
        cv.Optional(CONF_DEVICE_INFO): _validate_dpp_device_info,
        # Default: the AP's channel, else DEFAULT_DPP_CHANNEL
        cv.Optional(CONF_CHANNELS): cv.ensure_list(cv.int_range(min=1, max=14)),
        cv.Optional(
            CONF_TIMEOUT, default=DEFAULT_DPP_TIMEOUT
        ): cv.positive_time_period_milliseconds,
    }
)


def _dpp_schema(value: ConfigType | None) -> ConfigType:
    # A bare `dpp:` takes every default
    return DPP_SCHEMA({} if value is None else value)


WIFI_NETWORK_BASE = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(WiFiAP),
        cv.Optional(CONF_SSID): cv.sensitive(cv.ssid),
        cv.Optional(CONF_PASSWORD): cv.sensitive(validate_password),
        cv.Optional(CONF_CHANNEL): validate_channel,
        cv.Optional(
            CONF_MANUAL_IP, visibility=cv.Visibility.ADVANCED
        ): STA_MANUAL_IP_SCHEMA,
    }
)

CONF_AP_TIMEOUT = "ap_timeout"
WIFI_NETWORK_AP = WIFI_NETWORK_BASE.extend(
    {
        cv.Optional(
            CONF_AP_TIMEOUT, default=DEFAULT_AP_TIMEOUT
        ): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_AP_MODE, default=WIFI_AP_MODE_FALLBACK): _validate_ap_mode,
        cv.Optional(CONF_DNS_SERVERS): cv.All(
            cv.ensure_list(cv.ipv4address),
            cv.Length(min=1, max=2),
            _validate_dns_servers,
        ),
    }
)


def wifi_network_ap(value):
    if value is None:
        value = {}
    config = WIFI_NETWORK_AP(value)
    require_ipv4(DOMAIN, CONF_AP)(config)
    ap_mode = config[CONF_AP_MODE]
    if ap_mode == WIFI_AP_MODE_WISP and not config.get(CONF_PASSWORD):
        raise cv.Invalid(
            "WISP mode requires a password for the access point",
            path=[CONF_PASSWORD],
        )
    if (
        ap_mode != WIFI_AP_MODE_FALLBACK
        and config[CONF_AP_TIMEOUT].total_milliseconds == 0
    ):
        raise cv.Invalid(
            f"ap_timeout is how long ap_mode: {ap_mode} waits before a failed start is tried again; it cannot be 0",
            path=[CONF_AP_TIMEOUT],
        )
    if ap_mode != WIFI_AP_MODE_WISP and CONF_DNS_SERVERS in config:
        raise cv.Invalid("dns_servers requires ap_mode: WISP", path=[CONF_DNS_SERVERS])
    if CONF_MANUAL_IP in config and CORE.is_rp2:
        raise cv.Invalid(
            "Manual AP IP configuration is not supported on RP2040. "
            "The AP uses the default IP 192.168.4.1"
        )
    return config


WIFI_NETWORK_STA = WIFI_NETWORK_BASE.extend(
    {
        cv.Optional(CONF_BSSID): cv.mac_address,
        cv.Optional(CONF_HIDDEN): cv.boolean,
        cv.Optional(CONF_PRIORITY, default=0): cv.int_range(min=-128, max=127),
        cv.Optional(CONF_EAP): EAP_AUTH_SCHEMA,
    }
)


def validate_variant(_):
    if CORE.is_esp32:
        variant = get_esp32_variant()
        if variant in NO_WIFI_VARIANTS and "esp32_hosted" not in fv.full_config.get():
            raise cv.Invalid(f"WiFi requires component esp32_hosted on {variant}")
    if CORE.is_rp2:
        from esphome.components.rp2 import board_has_wifi, get_board

        if not board_has_wifi():
            raise cv.Invalid(
                f"Board '{get_board()}' does not have WiFi support (no CYW43 wireless chip). "
                f"Use a WiFi-capable board like 'rpipicow' or 'rpipico2w'."
            )


def _validate_min_auth_mode(value: str) -> str:
    if value == "WPA3" and CORE.is_esp8266:
        raise cv.Invalid("ESP8266 does not support WPA3; use WPA or WPA2 instead")
    return value


_VALIDATE_POWER_SAVE_MODE = cv.enum(WIFI_POWER_SAVE_MODES, upper=True)
_POWER_SAVE_MODE_DEFAULTS = {
    Platform.ESP8266: "none",
    Platform.ESP32: "light",
    Platform.RP2: "none",
    Platform.BK72XX: "none",
    Platform.RTL87XX: "none",
    Platform.LN882X: "none",
}


def _apply_power_save_mode_default(config: ConfigType) -> ConfigType:
    """Apply the platform default for power_save_mode, noting whether the user set it."""
    _get_data().power_save_mode_set = CONF_POWER_SAVE_MODE in config
    if CONF_POWER_SAVE_MODE not in config and (
        default := _POWER_SAVE_MODE_DEFAULTS.get(CORE.target_platform)
    ):
        config[CONF_POWER_SAVE_MODE] = _VALIDATE_POWER_SAVE_MODE(default)
    return config


def _apply_min_auth_mode_default(config):
    """Apply platform-specific default for min_auth_mode."""
    if CONF_MIN_AUTH_MODE not in config and (CORE.is_esp8266 or CORE.is_esp32):
        config[CONF_MIN_AUTH_MODE] = VALIDATE_WIFI_MIN_AUTH_MODE("WPA2")
    return config


def wifi_has_sta(config: ConfigType) -> bool:
    """Whether the validated config has at least one station network."""
    return bool(config.get(CONF_NETWORKS))


def _has_upstream(config: ConfigType, full_config: ConfigType) -> bool:
    """Whether a station network, ethernet or a modem can carry the AP that stays up."""
    return (
        wifi_has_sta(config)
        or CONF_ETHERNET in full_config
        or CONF_MODEM in full_config
    )


# Components that save station credentials at run time
_PROVISIONERS = ("captive_portal", "improv_ble", "improv_serial")


def coprocessor_lacks_5ghz(config: ConfigType) -> bool:
    """Return whether wifi runs on a co-processor without 5 GHz; for final validation."""
    from esphome.components.esp32_hosted import configured_variant

    return (
        config.get(CONF_USE_COPROCESSOR, False)
        and configured_variant() not in WIFI_5GHZ_VARIANTS
    )


def wifi_stays_ap_only(config: ConfigType, full_config: ConfigType) -> bool:
    """Whether no station can appear at run time: no networks, no DPP, no provisioner."""
    return not (
        wifi_has_sta(config)
        or CONF_DPP in config
        or any(c in full_config for c in _PROVISIONERS)
    )


def final_validate(config):
    has_sta = wifi_has_sta(config)
    has_ap = CONF_AP in config
    has_dpp = CONF_DPP in config
    full_config = fv.full_config.get()
    has_improv = "improv_ble" in full_config
    has_improv_serial = "improv_serial" in full_config
    has_captive_portal = "captive_portal" in full_config
    has_web_server = "web_server" in full_config
    if not (has_sta or has_ap or has_dpp or has_improv or has_improv_serial):
        raise cv.Invalid(
            "Please specify at least an SSID or an Access Point to create, or configure DPP (Easy Connect)."
        )

    ap_mode = config[CONF_AP][CONF_AP_MODE] if has_ap else WIFI_AP_MODE_FALLBACK
    ap_is_wisp = ap_mode == WIFI_AP_MODE_WISP
    # The AP stays up next to an upstream: the station, or ethernet or modem
    if ap_mode != WIFI_AP_MODE_FALLBACK and not _has_upstream(config, full_config):
        raise cv.Invalid(
            f"ap_mode: {ap_mode} needs a station network (wifi.ssid or wifi.networks), "
            "or ethernet or modem as the upstream interface"
        )
    # The scan after a connect would take the AP down again; with no way for a
    # network to appear at run time there is nothing for it to roam to.
    if (
        ap_mode == WIFI_AP_MODE_ALWAYS_ON
        and config[CONF_POST_CONNECT_ROAMING]
        and not wifi_stays_ap_only(config, full_config)
    ):
        raise cv.Invalid(
            "ap_mode: ALWAYS_ON is incompatible with post_connect_roaming. "
            "Please set post_connect_roaming: false in the wifi block."
        )
    if ap_is_wisp:
        # Every client packet passes through the WiFi driver, none through the device's own sockets
        require_high_performance_wifi()
        if has_captive_portal and CONF_DNS_SERVERS in config[CONF_AP]:
            # Clients find the portal through the AP's own address as resolver, which dns_servers replaces
            raise cv.Invalid(
                "dns_servers cannot be combined with captive_portal in WISP mode",
                path=[CONF_AP, CONF_DNS_SERVERS],
            )
        if CONF_DNS_SERVERS not in config[CONF_AP]:
            # The access point passes the upstream's resolvers on, which a static address has to name
            upstreams = [
                ([], config),
                *(
                    ([CONF_NETWORKS, i], network)
                    for i, network in enumerate(config.get(CONF_NETWORKS, []))
                ),
                (None, full_config.get(CONF_ETHERNET, {})),
            ]
            for path, network in upstreams:
                static = network.get(CONF_MANUAL_IP)
                if not static or not static[CONF_DNS1].is_unspecified:
                    continue
                if path is None:
                    raise cv.Invalid(
                        "ethernet manual_ip needs dns1 in WISP mode unless ap.dns_servers is set"
                    )
                raise cv.Invalid(
                    "manual_ip needs dns1 in WISP mode unless ap.dns_servers is set",
                    path=[*path, CONF_MANUAL_IP, CONF_DNS1],
                )

    if has_ap and not has_captive_portal and not has_web_server and not ap_is_wisp:
        _LOGGER.warning(
            "WiFi AP is configured but neither captive_portal nor web_server is enabled. "
            "The AP will not be usable for configuration or monitoring. "
            "Add 'captive_portal:' or 'web_server:' to your configuration."
        )
    if config.get(CONF_USE_COPROCESSOR):
        if "esp32_hosted" not in full_config:
            raise cv.Invalid(
                "use_coprocessor needs esp32_hosted", path=[CONF_USE_COPROCESSOR]
            )
        if not variant_has_wifi(get_esp32_variant()):
            raise cv.Invalid(
                "use_coprocessor is only for hosts with a Wi-Fi radio of their own; "
                "without one, Wi-Fi always runs on the co-processor",
                path=[CONF_USE_COPROCESSOR],
            )
        # Enterprise authentication and DPP run in the host's own supplicant
        if has_dpp:
            raise cv.Invalid(
                "dpp cannot be combined with use_coprocessor", path=[CONF_DPP]
            )
        if any(CONF_EAP in net for net in config.get(CONF_NETWORKS, [])):
            raise cv.Invalid(
                "eap cannot be combined with use_coprocessor", path=[CONF_NETWORKS]
            )
        # ESP-NOW and ESPectre's CSI capture would stay on the host radio, which Wi-Fi no longer initialises
        for component in ("espnow", "espectre"):
            if component in full_config:
                raise cv.Invalid(
                    f"{component} cannot be combined with use_coprocessor",
                    path=[CONF_USE_COPROCESSOR],
                )
        # band_mode is set on the co-processor; only an ESP32-C5 one has 5 GHz
        if CONF_BAND_MODE in config and coprocessor_lacks_5ghz(config):
            raise cv.Invalid(
                "band_mode with use_coprocessor needs an ESP32-C5 co-processor",
                path=[CONF_BAND_MODE],
            )
    if "esp32_hosted" in full_config and any(
        CONF_EAP in net for net in config.get(CONF_NETWORKS, [])
    ):
        _LOGGER.warning(
            "WPA2 Enterprise ('eap:') is not supported by the esp32_hosted coprocessor "
            "firmware ESPHome provides"
        )


def _consume_wifi_sockets(config: ConfigType) -> ConfigType:
    """Register UDP PCBs used internally by lwIP for DHCP and DNS.

    Needed on LibreTiny and RP2040 where we directly set MEMP_NUM_UDP_PCB (the
    raw PCB pool shared by both application sockets and lwIP internals like
    DHCP/DNS). On ESP32, CONFIG_LWIP_MAX_SOCKETS only controls the POSIX socket
    layer — DHCP/DNS use raw udp_new() which bypasses it entirely.
    """
    if not (CORE.is_bk72xx or CORE.is_rtl87xx or CORE.is_ln882x or CORE.is_rp2):
        return config
    from esphome.components import socket

    # lwIP allocates UDP PCBs for DHCP client and DNS resolver internally.
    # These are not application sockets but consume MEMP_NUM_UDP_PCB pool entries.
    socket.consume_sockets(2, "wifi.lwip_internal", socket.SocketType.UDP)(config)
    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    final_validate,
    validate_variant,
    _consume_wifi_sockets,
)


def _match_dpp_and_ap_channels(config: ConfigType) -> ConfigType:
    """Listening for DPP takes the radio off every other channel, so next to an access point
    it listens on the access point's channel only."""
    if (dpp := config.get(CONF_DPP)) is None:
        return config
    channels = dpp.get(CONF_CHANNELS)
    if (ap := config.get(CONF_AP)) is None:
        if channels is not None:
            return config
        ap_channel = None
    else:
        if str(config.get(CONF_BAND_MODE)) == "5GHZ":
            # The AP moves to a 5 GHz channel, while DPP listens on 2.4 GHz channels only
            raise cv.Invalid(
                "DPP cannot run next to an access point in 5 GHz only mode. Set 'band_mode' to "
                "'AUTO' or '2.4GHZ', or remove 'ap:' or 'dpp:'",
                path=[CONF_DPP],
            )
        ap_channel = ap.get(CONF_CHANNEL)
    if channels is None:
        channels = [ap_channel or DEFAULT_DPP_CHANNEL]
    elif len(channels) != 1 or ap_channel not in (None, channels[0]):
        raise cv.Invalid(
            "With 'ap:', DPP can only listen on the access point's channel. Set 'dpp: channels:' "
            "to one channel and 'ap: channel:' to the same channel, or remove one of them",
            path=[CONF_DPP, CONF_CHANNELS],
        )
    config = config.copy()
    config[CONF_DPP] = {**dpp, CONF_CHANNELS: channels}
    if ap is not None and ap_channel is None:
        config[CONF_AP] = {**ap, CONF_CHANNEL: channels[0]}
    return config


def _validate(config: ConfigType) -> ConfigType:
    if CONF_SSID in config:
        # Automatically move single network to 'networks' section
        config = config.copy()
        network = {CONF_SSID: config.pop(CONF_SSID)}
        if CONF_PASSWORD in config:
            network[CONF_PASSWORD] = config.pop(CONF_PASSWORD)
        if CONF_EAP in config:
            network[CONF_EAP] = config.pop(CONF_EAP)
        if CONF_HIDDEN in config:
            network[CONF_HIDDEN] = config.pop(CONF_HIDDEN)
        if CONF_NETWORKS in config:
            # In testing mode, merged component tests may have both ssid and networks
            # Just use the networks list and ignore the single ssid
            if not CORE.testing_mode:
                raise cv.Invalid(
                    "You cannot use the 'ssid:' option together with 'networks:'. Please "
                    "copy your network into the 'networks:' key"
                )
        else:
            config[CONF_NETWORKS] = cv.ensure_list(WIFI_NETWORK_STA)(network)

    if (CONF_NETWORKS not in config) and (CONF_AP not in config):
        config = config.copy()
        config[CONF_NETWORKS] = []

    if CONF_USE_ADDRESS not in config:
        use_address = CORE.name + config[CONF_DOMAIN]
        if CONF_MANUAL_IP in config:
            use_address = str(config[CONF_MANUAL_IP][CONF_STATIC_IP])
        elif CONF_NETWORKS in config:
            ips = {
                str(net[CONF_MANUAL_IP][CONF_STATIC_IP])
                for net in config[CONF_NETWORKS]
                if CONF_MANUAL_IP in net
            }
            if len(ips) > 1:
                raise cv.Invalid(
                    "Must specify use_address when using multiple static IP addresses."
                )
            if len(ips) == 1:
                use_address = next(iter(ips))

        config[CONF_USE_ADDRESS] = use_address

    return config


def _report_provisioning_credentials(config):
    """Report baked-in STA credentials to the provisioning component (if used).

    `_validate` has already folded any ``ssid``/``password`` into ``networks``, so a
    non-empty list means credentials are set in the config. `provisioning:` warns
    about this, since a device that uses a provisioning window should get its
    credentials on first connection instead.
    """
    from esphome.components import provisioning

    if wifi_has_sta(config):
        provisioning.report_hardcoded_credentials("wifi")
    elif CONF_AP in config:
        # An access point with no station credentials: the AP shuts down when the
        # provisioning window closes, so `provisioning:` warns that the device may
        # become unreachable until power-cycled.
        provisioning.report_ap_without_sta()
    return config


CONF_PASSIVE_SCAN = "passive_scan"

FAST_CONNECT_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_ENABLED, default=True): cv.boolean,
        **preferences.storage_schema(),
    }
)


def _fast_connect_schema(value: Any) -> ConfigType:
    """Accept the historic plain boolean (including boolean-like strings from
    substitutions) or a dict with enabled/storage keys."""
    if not isinstance(value, dict):
        value = {CONF_ENABLED: value}
    return FAST_CONNECT_SCHEMA(value)


CONF_LEASE_CACHE = "lease_cache"
CONF_MAX_AGE = "max_age"

LEASE_CACHE_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_ENABLED, default=True): cv.boolean,
        # Defaults to RTC in _lease_cache_schema; flash wears and must be opted into.
        cv.Optional(CONF_STORAGE): preferences.validate_storage,
        cv.Optional(CONF_MAX_AGE): cv.positive_time_period_seconds,
    }
)


def _lease_cache_schema(value: Any) -> ConfigType:
    """Accept a plain boolean shorthand or a dict with enabled/storage/max_age keys."""
    if not isinstance(value, dict):
        value = {CONF_ENABLED: value}
    value = LEASE_CACHE_SCHEMA(value)
    if value[CONF_ENABLED]:
        cv.only_on_esp32(value)
        require_ipv4(DOMAIN, CONF_LEASE_CACHE)(value)
        if CONF_STORAGE not in value:
            if not preferences.rtc_supported():
                raise cv.Invalid(
                    "This ESP32 variant has no RTC memory; set 'storage: flash' to "
                    "cache the lease in flash",
                    path=[CONF_STORAGE],
                )
            value[CONF_STORAGE] = preferences.STORAGE_RTC
    return value


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(WiFiComponent),
            cv.Optional(CONF_NETWORKS): cv.All(
                cv.ensure_list(WIFI_NETWORK_STA), cv.Length(max=MAX_WIFI_NETWORKS)
            ),
            cv.Optional(CONF_SSID): cv.sensitive(cv.ssid),
            cv.Optional(CONF_PASSWORD): cv.sensitive(validate_password),
            cv.Optional(CONF_HIDDEN): cv.boolean,
            cv.Optional(
                CONF_MANUAL_IP, visibility=cv.Visibility.ADVANCED
            ): STA_MANUAL_IP_SCHEMA,
            cv.Optional(CONF_EAP): EAP_AUTH_SCHEMA,
            cv.Optional(CONF_AP): wifi_network_ap,
            cv.Optional(CONF_DPP): cv.All(cv.only_on_esp32, _dpp_schema),
            cv.SplitDefault(CONF_USE_COPROCESSOR, esp32=False): cv.All(
                cv.boolean, cv.only_on_esp32
            ),
            cv.Optional(CONF_DOMAIN, default=".local"): cv.domain_name,
            cv.Optional(
                CONF_REBOOT_TIMEOUT, default=DEFAULT_REBOOT_TIMEOUT
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_POWER_SAVE_MODE): _VALIDATE_POWER_SAVE_MODE,
            cv.Optional(CONF_FAST_CONNECT, default=False): _fast_connect_schema,
            cv.Optional(CONF_LEASE_CACHE, default=False): _lease_cache_schema,
            cv.Optional(CONF_USE_ADDRESS): cv.string_strict,
            cv.Optional(CONF_MIN_AUTH_MODE): cv.All(
                VALIDATE_WIFI_MIN_AUTH_MODE,
                cv.only_on([Platform.ESP32, Platform.ESP8266]),
                _validate_min_auth_mode,
            ),
            cv.SplitDefault(CONF_OUTPUT_POWER, esp8266=20.0): cv.All(
                cv.decibel, cv.float_range(min=8.5, max=20.5)
            ),
            cv.SplitDefault(CONF_ENABLE_BTM, esp32=False): cv.All(
                cv.boolean, cv.only_on_esp32
            ),
            cv.SplitDefault(CONF_ENABLE_RRM, esp32=False): cv.All(
                cv.boolean, cv.only_on_esp32
            ),
            # Verifies WPA3 SAE-PK access points; they also accept plain SAE. About 6 KB.
            cv.SplitDefault(CONF_ENABLE_SAE_PK, esp32=False): cv.All(
                cv.boolean, cv.only_on_esp32
            ),
            cv.Optional(CONF_BAND_MODE): cv.All(
                cv.enum(WIFI_BAND_MODES, upper=True),
                cv.only_on_esp32,
                only_on_variant(supported=WIFI_5GHZ_VARIANTS),
            ),
            cv.Optional(CONF_PHY_MODE): cv.All(
                cv.enum(WIFI_8266_PHY_MODES, upper=True),
                cv.only_on_esp8266,
            ),
            cv.Optional(CONF_PASSIVE_SCAN, default=False): cv.boolean,
            cv.Optional(CONF_ENABLE_ON_BOOT, default=True): cv.boolean,
            cv.Optional(CONF_POST_CONNECT_ROAMING, default=True): cv.boolean,
            cv.Optional(CONF_ON_AP_START): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_AP_STOP): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_CONNECT): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_DISCONNECT): automation.validate_automation(
                single=True
            ),
            cv.Optional(CONF_ON_DPP_URI): automation.validate_automation(single=True),
            cv.Optional(CONF_USE_PSRAM): cv.All(
                cv.only_on_esp32, cv.requires_component("psram"), cv.boolean
            ),
        }
    ),
    cv.key_requires((CONF_ON_AP_START, CONF_ON_AP_STOP), CONF_AP),
    cv.key_requires(CONF_ON_DPP_URI, CONF_DPP),
    cv.key_requires(CONF_PASSWORD, CONF_SSID),
    cv.key_requires(
        CONF_HIDDEN,
        CONF_SSID,
        hint="With 'networks', put 'hidden' inside the network entry",
    ),
    _apply_min_auth_mode_default,
    _apply_power_save_mode_default,
    _validate,
    _match_dpp_and_ap_channels,
    _report_provisioning_credentials,
)


def _eap_string(value: str | None) -> cg.Expression | str:
    """A std::string field whose literal stays in flash on ESP8266."""
    return cg.progmem_string(value) if value else ""


def eap_auth(config):
    if config is None:
        return None
    ca_cert = ""
    if CONF_CERTIFICATE_AUTHORITY in config:
        ca_cert = wpa2_eap.read_relative_config_path(config[CONF_CERTIFICATE_AUTHORITY])
    client_cert = ""
    if CONF_CERTIFICATE in config:
        client_cert = wpa2_eap.read_relative_config_path(config[CONF_CERTIFICATE])
    key = ""
    if CONF_KEY in config:
        key = wpa2_eap.read_relative_config_path(config[CONF_KEY])
    return cg.StructInitializer(
        EAPAuth,
        ("identity", _eap_string(config.get(CONF_IDENTITY))),
        ("username", _eap_string(config.get(CONF_USERNAME))),
        ("password", _eap_string(config.get(CONF_PASSWORD))),
        ("ca_cert", ca_cert),
        ("client_cert", client_cert),
        ("client_key", key),
        ("ttls_phase_2", config.get(CONF_TTLS_PHASE_2)),
    )


def manual_ip_entry(config: ConfigType) -> bytes:
    """Pack manual IP settings as one MANUAL_IP_TABLE row (MANUAL_IP_ENTRY_SIZE bytes)."""
    no_dns = IPv4Address(0)
    addresses = (
        config[CONF_STATIC_IP],
        config[CONF_GATEWAY],
        config[CONF_SUBNET],
        config.get(CONF_DNS1, no_dns),
        config.get(CONF_DNS2, no_dns),
    )
    return b"".join(address.packed for address in addresses)


def wifi_network(config, ap, manual_ip_index: int | None):
    # The setters copy the text, so the literal can stay in flash on ESP8266.
    if (ssid := config.get(CONF_SSID)) is not None:
        cg.add(ap.set_ssid(cg.FlashStringLiteral(ssid)))
    if (password := config.get(CONF_PASSWORD)) is not None:
        cg.add(ap.set_password(cg.FlashStringLiteral(password)))
    if CONF_EAP in config:
        cg.add(ap.set_eap(eap_auth(config[CONF_EAP])))
        cg.add_define("USE_WIFI_WPA2_EAP")
    if (bssid := config.get(CONF_BSSID)) is not None:
        cg.add(ap.set_bssid([HexInt(i) for i in bssid.parts]))
    cg.add_optional(ap.set_hidden, config.get(CONF_HIDDEN))
    cg.add_optional(ap.set_channel, config.get(CONF_CHANNEL))
    cg.add_optional(ap.set_manual_ip, manual_ip_index)
    # priority_ is 0 in C++; skip the setter when the config matches it.
    if (priority := config.get(CONF_PRIORITY, 0)) != 0:
        cg.add(ap.set_priority(priority))

    return ap


def _coprocessor_high_performance_wifi(psram_guaranteed: bool) -> None:
    """Espressif's ESP32-C6 values (esp-idf wifi/iperf sdkconfig.defaults.esp32p4) for esp_wifi_remote."""
    if "esp32_hosted" not in CORE.loaded_integrations:
        return
    from esphome.components.esp32_hosted import get_coprocessor_variant

    if get_coprocessor_variant() != const.VARIANT_ESP32C6:
        _LOGGER.info("Keeping the co-processor's default WiFi settings")
        return
    _LOGGER.info("Applying high-performance WiFi settings to the ESP32-C6 co-processor")
    add_idf_sdkconfig_option("CONFIG_WIFI_RMT_STATIC_RX_BUFFER_NUM", 16)
    add_idf_sdkconfig_option("CONFIG_WIFI_RMT_DYNAMIC_RX_BUFFER_NUM", 64)
    # With guaranteed PSRAM, esp_wifi_remote only offers static TX buffers
    if not psram_guaranteed:
        add_idf_sdkconfig_option("CONFIG_WIFI_RMT_DYNAMIC_TX_BUFFER_NUM", 64)
    add_idf_sdkconfig_option("CONFIG_WIFI_RMT_AMPDU_TX_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_WIFI_RMT_TX_BA_WIN", 32)
    add_idf_sdkconfig_option("CONFIG_WIFI_RMT_AMPDU_RX_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_WIFI_RMT_RX_BA_WIN", 32)


@coroutine_with_priority(CoroPriority.COMMUNICATION)
async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])

    prio = get_network_priority("wifi")
    if prio is not None:
        cg.set_setup_priority(var, prio)
    add_use_address(var, config[CONF_USE_ADDRESS])

    # Track if any network uses Enterprise authentication
    has_eap = False
    # Rows of MANUAL_IP_TABLE; networks with the same settings share one. At most
    # MAX_WIFI_NETWORKS + 1 (the AP) rows, so an index never reaches MANUAL_IP_NONE (0xFF).
    manual_ip_entries: list[bytes] = []

    def manual_ip_index(ip_config: ConfigType | None) -> int | None:
        if ip_config is None:
            return None
        entry = manual_ip_entry(ip_config)
        if entry not in manual_ip_entries:
            manual_ip_entries.append(entry)
        return manual_ip_entries.index(entry)

    networks = config.get(CONF_NETWORKS, [])
    # set_sta() stores one network at run time even when none is configured
    _request_network_slot(_MINIMUM_KEY)
    for _ in networks:
        _request_network_slot(_NETWORKS_KEY)

    def add_sta(ap: cg.MockObj, network: dict) -> None:
        ip_config = network.get(CONF_MANUAL_IP, config.get(CONF_MANUAL_IP))
        cg.add(var.add_sta(wifi_network(network, ap, manual_ip_index(ip_config))))

    for network in networks:
        if CONF_EAP in network:
            has_eap = True
        cg.with_local_variable(network[CONF_ID], WiFiAP(), add_sta, network)

    if CONF_AP in config:
        conf = config[CONF_AP]
        ap_ip_index = manual_ip_index(conf.get(CONF_MANUAL_IP))
        cg.with_local_variable(
            conf[CONF_ID],
            WiFiAP(),
            lambda ap: cg.add(var.set_ap(wifi_network(conf, ap, ap_ip_index))),
        )
        # Skip the setter when the config matches the C++ initializer.
        if (ap_timeout := conf[CONF_AP_TIMEOUT]) != DEFAULT_AP_TIMEOUT_PERIOD:
            cg.add(var.set_ap_timeout(ap_timeout))
        if conf[CONF_AP_MODE] != WIFI_AP_MODE_FALLBACK:
            cg.add_define("USE_WIFI_AP_PERSISTENT")
        if conf[CONF_AP_MODE] == WIFI_AP_MODE_WISP:
            cg.add_define("USE_WIFI_AP_WISP")
            add_idf_sdkconfig_option("CONFIG_LWIP_IP_FORWARD", True)
            add_idf_sdkconfig_option("CONFIG_LWIP_IPV4_NAPT", True)
            if "captive_portal" in CORE.config:
                # Starts without a resolver, offering its own address so lookups reach the portal
                cg.add_define("USE_WIFI_AP_WISP_PORTAL")
            if dns_servers := conf.get(CONF_DNS_SERVERS):
                cg.add_define("USE_WIFI_AP_WISP_STATIC_DNS")
                # As lwIP stores an IPv4 address: the four bytes read as one little-endian word
                for i, ip in enumerate(dns_servers):
                    cg.add_define(
                        f"WIFI_AP_WISP_DNS_{i}", int.from_bytes(ip.packed, "little")
                    )
        cg.add_define("USE_WIFI_AP")
        # The LN882H radio cannot run the AP and STA together; the fallback AP
        # takes turns with the networks instead.
        if CORE.is_ln882x:
            cg.add_define("USE_WIFI_AP_EXCLUSIVE")

    # wifi_component_pico_w.cpp takes the end of a join and the AP's stations from the driver's events
    # and joins open networks without a key
    if CORE.is_rp2:
        cg.add_build_flag("-Wl,--wrap=cyw43_cb_process_async_event")
        cg.add_build_flag("-Wl,--wrap=cyw43_ll_wifi_join")

    # ESP32: register the WiFi stack with the esp32 sdkconfig reconciler, which
    # drops SoftAP support / the LWIP DHCP server when AP mode is unused.
    if CORE.is_esp32:
        request_wifi(ap=CONF_AP in config)
        # A host with its own radio reaches the esp32_hosted co-processor's Wi-Fi only via esp_wifi_remote_*
        if config.get(CONF_USE_COPROCESSOR):
            cg.add_define("USE_WIFI_REMOTE")
            # esp_hosted 3.1 posts WIFI_EVENT, the esp_wifi_remote 1.6 netif handlers wait on the undefined
            # WIFI_REMOTE_EVENT
            cg.add_build_flag("-Wl,--defsym=WIFI_REMOTE_EVENT=WIFI_EVENT")
            # esp_hosted's iTWT wrappers reuse esp_wifi_* names that the host's own driver defines
            add_idf_sdkconfig_option("CONFIG_ESP_HOSTED_HOST_FEAT_WIFI_EXT_ITWT", False)

    if (dpp := config.get(CONF_DPP)) is not None:
        add_idf_sdkconfig_option("CONFIG_ESP_WIFI_DPP_SUPPORT", True)
        add_idf_sdkconfig_option("CONFIG_ESP_HOSTED_HOST_FEAT_WIFI_EXT_DPP", True)
        if (key := dpp.get(CONF_PRIVATE_KEY)) is not None:
            cg.add(var.set_dpp_key(f"{DPP_KEY_DER_PREFIX}{key}{DPP_KEY_DER_SUFFIX}"))
        if (info := dpp.get(CONF_DEVICE_INFO)) is not None:
            cg.add(var.set_dpp_device_info(info))
        cg.add(var.set_dpp_channels(",".join(str(c) for c in dpp[CONF_CHANNELS])))
        if (timeout := dpp[CONF_TIMEOUT]) != cv.time_period(DEFAULT_DPP_TIMEOUT):
            cg.add(var.set_dpp_timeout(timeout))
        cg.add_define("USE_WIFI_DPP")

    # Disable Enterprise WiFi support if no EAP is configured
    if CORE.is_esp32:
        add_idf_sdkconfig_option("CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT", has_eap)
        if has_eap:
            # The supplicant's Kconfig select cannot override the IDF 5 TLS
            # role choice; the EAP client talks to mbedTLS directly (no
            # esp-tls) and needs every trimmed extra.
            require_mbedtls_tls()
            require_mbedtls_tls_extras()

    # Only define USE_WIFI_MANUAL_IP if any AP uses manual IP
    if manual_ip_entries:
        cg.add_define("USE_WIFI_MANUAL_IP")
        cg.extern_progmem_array(
            "esphome::wifi::MANUAL_IP_TABLE",
            cg.uint8,
            list(b"".join(manual_ip_entries)),
        )

    # The C++ initializers are DEFAULT_REBOOT_TIMEOUT, power save NONE and minimum
    # auth WPA2; skip the setters when the config matches them.
    if (reboot_timeout := config[CONF_REBOOT_TIMEOUT]) != cv.time_period(
        DEFAULT_REBOOT_TIMEOUT
    ):
        cg.add(var.set_reboot_timeout(reboot_timeout))
    if (power_save_mode := config[CONF_POWER_SAVE_MODE]) != "NONE":
        if reasons := CORE.data.get(POWER_SAVE_OFF_REASONS_KEY):
            # The platform default is dropped silently; only a mode the user chose warns
            if _get_data().power_save_mode_set:
                _LOGGER.warning(
                    "power_save_mode %s is not applied: %s",
                    power_save_mode,
                    "; ".join(reasons),
                )
        else:
            cg.add(var.set_power_save_mode(power_save_mode))
    # From here on force_power_save_off() can no longer take effect
    CORE.data[POWER_SAVE_APPLIED_KEY] = True
    if (
        min_auth_mode := config.get(CONF_MIN_AUTH_MODE)
    ) is not None and min_auth_mode != "WPA2":
        cg.add(var.set_min_auth_mode(min_auth_mode))
    fast_connect = config[CONF_FAST_CONNECT]
    if fast_connect[CONF_ENABLED]:
        cg.add_define("USE_WIFI_FAST_CONNECT")
        # The storage default preserves this preference's historic location:
        # ESP8266 has always used RTC memory; every other platform effectively
        # used flash (the in_flash flag was previously ignored outside ESP8266).
        if preferences.is_in_flash(fast_connect[CONF_STORAGE]):
            cg.add_define("USE_WIFI_FAST_CONNECT_IN_FLASH")
    lease_cache = config[CONF_LEASE_CACHE]
    if lease_cache[CONF_ENABLED]:
        cg.add_define("USE_WIFI_LEASE_CACHE")
        # is_in_flash() also emits USE_ESP32_RTC_PREFERENCES when rtc is chosen.
        if preferences.is_in_flash(lease_cache[CONF_STORAGE]):
            cg.add_define("USE_WIFI_LEASE_CACHE_IN_FLASH")
        if (max_age := lease_cache.get(CONF_MAX_AGE)) is not None:
            cg.add(var.set_lease_cache_max_age(int(max_age.total_seconds)))
    # passive_scan defaults to false in C++ - only set if true
    if config[CONF_PASSIVE_SCAN]:
        cg.add(var.set_passive_scan(True))
    if (output_power := config.get(CONF_OUTPUT_POWER)) is not None:
        cg.add(var.set_output_power(output_power))
        if CORE.is_esp32:
            # Set PHY max TX power to match output_power so calibration also uses
            # reduced power. This prevents brownout during PHY init on marginal
            # power supplies, which is critical for OTA updates with rollback enabled.
            # Kconfig range is 10-20, ESPHome allows 8.5-20.5
            phy_tx_power = max(10, min(20, math.ceil(output_power)))
            add_idf_sdkconfig_option("CONFIG_ESP_PHY_MAX_WIFI_TX_POWER", phy_tx_power)
    # enable_on_boot defaults to true in C++ - only set if false
    if not config[CONF_ENABLE_ON_BOOT]:
        cg.add(var.set_enable_on_boot(False))

    # LN882x: hand the SDK the BSSID LibreTiny 1.13 drops (see wifi_component_libretiny.cpp); remove once fixed upstream.
    if CORE.is_ln882x:
        cg.add_build_flag("-Wl,--wrap=wifi_sta_connect")

    # post_connect_roaming defaults to true in C++ - disable if user disabled it
    # or if 802.11k/v is enabled (driver handles roaming natively)
    if (
        not config[CONF_POST_CONNECT_ROAMING]
        or config.get(CONF_ENABLE_BTM)
        or config.get(CONF_ENABLE_RRM)
    ):
        cg.add(var.set_post_connect_roaming(False))

    if CORE.is_esp8266:
        cg.add_library("ESP8266WiFi", None)
        if not has_eap:
            # Use the boot ROM's AES-128 key expansion instead of the SDK copy; the
            # Enterprise TLS client needs AES-256, so EAP builds keep the SDK copy.
            cg.add_build_flag("-Wl,--wrap=rijndaelKeySetupEnc")
        if (phy_mode := config.get(CONF_PHY_MODE)) is not None:
            cg.add_define("USE_WIFI_PHY_MODE")
            cg.add(var.set_phy_mode(phy_mode))
    elif CORE.is_rp2:
        cg.add_library("WiFi", None)

    if CORE.is_esp32:
        if config[CONF_ENABLE_BTM] or config[CONF_ENABLE_RRM]:
            add_idf_sdkconfig_option("CONFIG_WPA_11KV_SUPPORT", True)
            cg.add_define("USE_WIFI_11KV_SUPPORT")
        if config[CONF_ENABLE_BTM]:
            cg.add(var.set_btm(config[CONF_ENABLE_BTM]))
        if config[CONF_ENABLE_RRM]:
            cg.add(var.set_rrm(config[CONF_ENABLE_RRM]))
        set_idf_sdkconfig_default(
            "CONFIG_ESP_WIFI_ENABLE_SAE_PK", config[CONF_ENABLE_SAE_PK]
        )
        if idf_version() >= cv.Version(6, 0, 0):
            # A station in WPA3 compatible mode is refused by an access point that only
            # has an RSNE Override 2 element. ESP-IDF 5 has no such mode.
            set_idf_sdkconfig_default("CONFIG_ESP_WIFI_WPA3_COMPATIBLE_SUPPORT", False)
        cg.add_optional(var.set_band_mode, config.get(CONF_BAND_MODE))

    if config.get(CONF_USE_PSRAM):
        add_idf_sdkconfig_option("CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP", True)

    # Apply high performance WiFi settings if a component or the network config asked for them
    if CORE.is_esp32 and has_high_performance_wifi():
        # Check if PSRAM is guaranteed (set by psram component during final validation)
        psram_guaranteed = psram_is_guaranteed()

        # Always allocate WiFi buffers in PSRAM if available
        add_idf_sdkconfig_option("CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP", True)

        if get_esp32_variant() in NO_WIFI_VARIANTS or config.get(CONF_USE_COPROCESSOR):
            # Wi-Fi runs on the co-processor, which ignores CONFIG_ESP_WIFI_* and uses its own
            _coprocessor_high_performance_wifi(psram_guaranteed)
        elif psram_guaranteed:
            _LOGGER.info(
                "Applying high-performance WiFi settings (PSRAM guaranteed): 512 RX buffers, 32 TX buffers"
            )
            # PSRAM is guaranteed - use aggressive settings
            # Higher maximum values are allowed because CONFIG_LWIP_WND_SCALE may be set to true in networking component
            # Based on https://github.com/espressif/esp-adf/issues/297#issuecomment-783811702

            # Large dynamic RX buffers (requires PSRAM)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM", 16)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM", 512)

            # Static TX buffers for better performance
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_STATIC_TX_BUFFER", True)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_TX_BUFFER_TYPE", 0)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_CACHE_TX_BUFFER_NUM", 32)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM", 8)

            # AMPDU settings optimized for PSRAM
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_AMPDU_TX_ENABLED", True)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_TX_BA_WIN", 16)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_AMPDU_RX_ENABLED", True)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_RX_BA_WIN", 32)
        else:
            _LOGGER.info(
                "Applying optimized WiFi settings: 64 RX buffers, 64 TX buffers"
            )
            # PSRAM not guaranteed - use more conservative, but still optimized settings
            # Based on https://github.com/espressif/esp-idf/blob/release/v5.4/examples/wifi/iperf/sdkconfig.defaults.esp32

            # Standard buffer counts
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM", 16)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM", 64)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER_NUM", 64)

            # Standard AMPDU settings
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_AMPDU_TX_ENABLED", True)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_TX_BA_WIN", 32)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_AMPDU_RX_ENABLED", True)
            add_idf_sdkconfig_option("CONFIG_ESP_WIFI_RX_BA_WIN", 32)

    cg.add_define("USE_WIFI")

    # must register before OTA safe mode check
    await cg.register_component(var, config)

    await cg.past_safe_mode()

    for conf_key, define, setter in (
        (CONF_ON_AP_START, "USE_WIFI_AP_START_TRIGGER", var.set_on_ap_start),
        (CONF_ON_AP_STOP, "USE_WIFI_AP_STOP_TRIGGER", var.set_on_ap_stop),
        (CONF_ON_CONNECT, "USE_WIFI_CONNECT_TRIGGER", var.set_on_connect),
        (CONF_ON_DISCONNECT, "USE_WIFI_DISCONNECT_TRIGGER", var.set_on_disconnect),
    ):
        if (conf := config.get(conf_key)) is not None:
            cg.add_define(define)
            cg.add(setter(await automation.build_trigger_callback([], conf, params=[])))

    if (on_dpp_uri := config.get(CONF_ON_DPP_URI)) is not None:
        cg.add_define("USE_WIFI_DPP_URI_TRIGGER")
        await automation.build_callback_automation(
            var, "add_on_dpp_uri_callback", [(cg.const_char_ptr, "uri")], on_dpp_uri
        )

    CORE.add_job(final_step)


WIFI_AUTOMATION_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(WiFiComponent),
    }
)

for _name, _check in (
    ("wifi.connected", "is_connected()"),
    ("wifi.enabled", "is_disabled() == false"),
    ("wifi.ap_active", "is_ap_active()"),
):
    automation.register_apply_condition(_name, WIFI_AUTOMATION_SCHEMA, _check)

for _name, _call in (
    ("wifi.enable", "enable()"),
    ("wifi.disable", "disable()"),
    ("wifi.roam", "force_roam_check()"),
):
    automation.register_apply_action(
        _name, WIFI_AUTOMATION_SCHEMA, automation.ApplyCall(_call)
    )


KEEP_SCAN_RESULTS_KEY = "wifi_keep_scan_results"
RUNTIME_POWER_SAVE_KEY = "wifi_runtime_power_save"
POWER_SAVE_OFF_REASONS_KEY = "wifi_power_save_off_reasons"
POWER_SAVE_APPLIED_KEY = "wifi_power_save_applied"
RUNTIME_ROAMING_SUPPRESSION_KEY = "wifi_runtime_roaming_suppression"


@dataclass
class WifiData:
    power_save_mode_set: bool = False
    # A scan results listener needs every network found
    full_scan_results: bool = False


_get_data = core_data_accessor(DOMAIN, WifiData)


SCAN_RESULTS_LOCK_KEY = "wifi_scan_results_lock"

# Size of the station list: one slot per YAML network plus the slots components
# request with request_wifi_network_slots(), at least one. The counter emits the
# largest count of any key, so the minimum is its own key.
NETWORK_COUNT_DEFINE = "WIFI_NETWORK_COUNT"
_NETWORKS_KEY = "networks"
_MINIMUM_KEY = "minimum"
_request_network_slot = cg.slot_counter(NETWORK_COUNT_DEFINE)

_request_ip_state_slot = cg.slot_counter("ESPHOME_WIFI_IP_STATE_LISTENERS")
_request_scan_results_slot = cg.slot_counter("ESPHOME_WIFI_SCAN_RESULTS_LISTENERS")
_request_connect_state_slot = cg.slot_counter("ESPHOME_WIFI_CONNECT_STATE_LISTENERS")
_request_power_save_slot = cg.slot_counter("ESPHOME_WIFI_POWER_SAVE_LISTENERS")
_request_ap_start_slot = cg.slot_counter("ESPHOME_WIFI_AP_START_LISTENERS")


def request_wifi_scan_results():
    """Request that WiFi scan results be kept in memory after connection.

    Components that need access to scan results after WiFi is connected should
    call this function during their code generation. This prevents the WiFi component from
    freeing scan result memory after successful connection.
    """
    CORE.data[KEEP_SCAN_RESULTS_KEY] = True


def request_wifi_scan_results_lock() -> None:
    """Request that scan results be guarded by a lock for cross-task readers.

    Components that read WiFi scan results from a task other than the main loop
    (for example a web server handler) must call this function during their code
    generation, and their C++ code must hold a wifi::ScanResultsLock while
    iterating get_scan_result(). On multi-threaded platforms this compiles in a
    lock that scan result writers hold; on single-threaded platforms it compiles
    to nothing.
    """
    CORE.data[SCAN_RESULTS_LOCK_KEY] = True


def force_power_save_off(reason: str) -> None:
    """Keep the station out of WiFi power save regardless of power_save_mode.

    Components whose platform cannot run power save safely call this from their
    final validation (FINAL_VALIDATE_SCHEMA), which always runs before any code
    generation. Every distinct reason is kept; when the configured mode is not
    NONE, wifi's code generation logs them and skips the mode. Calling it once
    wifi has generated its code is too late and raises.
    """
    if POWER_SAVE_APPLIED_KEY in CORE.data:
        raise EsphomeError(
            "wifi.force_power_save_off() must be called from final validation, "
            "before wifi generates its code"
        )
    reasons: list[str] = CORE.data.setdefault(POWER_SAVE_OFF_REASONS_KEY, [])
    if reason not in reasons:
        reasons.append(reason)


def request_network_list_scan() -> None:
    """Compile in WiFiComponent::start_network_list_scan(), a full scan while connected."""
    cg.add_define("USE_WIFI_NETWORK_LIST_SCAN")


def request_long_range() -> None:
    """Add Espressif Long Range to the ESP32 station protocols, set before the driver starts."""
    cg.add_define("USE_WIFI_LONG_RANGE")


def station_band_is_2ghz_only() -> bool:
    """Return whether wifi is configured with band_mode 2.4GHZ; for final validation."""
    wifi_config = fv.full_config.get().get(DOMAIN)
    return wifi_config is not None and wifi_config.get(CONF_BAND_MODE) == "2.4GHZ"


def enable_runtime_power_save_control():
    """Enable runtime WiFi power save control.

    Components that need to dynamically switch WiFi power saving on/off for latency
    performance (e.g., audio streaming, large data transfers) should call this
    function during their code generation. This enables the request_high_performance()
    and release_high_performance() APIs.

    Only supported on ESP32.
    """
    CORE.data[RUNTIME_POWER_SAVE_KEY] = True


def enable_runtime_roaming_suppression() -> None:
    """Enable runtime suppression of post-connect roaming scans.

    Components that are disrupted by the radio briefly going off-channel during a
    roaming scan (e.g., audio playback) should call this function during their code
    generation. This enables set_roaming_suppressed() and its request_roaming_suppression()
    and release_roaming_suppression() wrappers, which pause periodic roaming scans while active.

    Only supported on ESP32.
    """
    CORE.data[RUNTIME_ROAMING_SUPPRESSION_KEY] = True


def request_ip_state_listener() -> None:
    """Reserve an IP state callback slot; call once per callback from to_code."""
    cg.add_define("USE_WIFI_IP_STATE_LISTENERS")
    _request_ip_state_slot()


def request_scan_results_listener() -> None:
    """Reserve a scan results callback slot; call once per callback from to_code.

    The callback gets every network found; call request_wifi_scan_results() too if the
    results are read after connecting.
    """
    _get_data().full_scan_results = True
    cg.add_define("USE_WIFI_SCAN_RESULTS_LISTENERS")
    _request_scan_results_slot()


def request_connect_state_listener() -> None:
    """Reserve a connect state callback slot; call once per callback from to_code."""
    cg.add_define("USE_WIFI_CONNECT_STATE_LISTENERS")
    _request_connect_state_slot()


def request_power_save_listener() -> None:
    """Reserve a power save callback slot; call once per callback from to_code."""
    cg.add_define("USE_WIFI_POWER_SAVE_LISTENERS")
    _request_power_save_slot()


def request_ap_start_listener() -> None:
    """Reserve an AP start callback slot; call once per callback from to_code. No-op without an AP."""
    if CONF_AP not in CORE.config[DOMAIN]:
        return
    cg.add_define("USE_WIFI_AP_START_LISTENERS")
    _request_ap_start_slot()


def request_wifi_ip_state_listener() -> None:
    """Deprecated alias of request_ip_state_listener(), removed in 2027.7.0."""
    _LOGGER.warning(
        "wifi.request_wifi_ip_state_listener() is deprecated and will be removed in 2027.7.0; "
        "use wifi.request_ip_state_listener()"
    )
    request_ip_state_listener()


def request_wifi_scan_results_listener() -> None:
    """Deprecated alias of request_scan_results_listener(), removed in 2027.7.0."""
    _LOGGER.warning(
        "wifi.request_wifi_scan_results_listener() is deprecated and will be removed in 2027.7.0; "
        "use wifi.request_scan_results_listener()"
    )
    request_scan_results_listener()


def request_wifi_connect_state_listener() -> None:
    """Deprecated alias of request_connect_state_listener(), removed in 2027.7.0."""
    _LOGGER.warning(
        "wifi.request_wifi_connect_state_listener() is deprecated and will be removed in 2027.7.0; "
        "use wifi.request_connect_state_listener()"
    )
    request_connect_state_listener()


def request_wifi_power_save_listener() -> None:
    """Deprecated alias of request_power_save_listener(), removed in 2027.7.0."""
    _LOGGER.warning(
        "wifi.request_wifi_power_save_listener() is deprecated and will be removed in 2027.7.0; "
        "use wifi.request_power_save_listener()"
    )
    request_power_save_listener()


def request_wifi_network_slots(count: int) -> None:
    """Request station slots for networks a component adds at run time.

    The station list is sized at build time from the networks in the YAML.
    Components that call add_sta() with networks of their own must call this
    function during their code generation, or add_sta() drops those networks.
    Requests from several components add up. A request made after the station
    list size was emitted raises.
    """
    if count < 1:
        raise ValueError(
            f"request_wifi_network_slots() needs a count of at least 1, got {count}"
        )
    for _ in range(count):
        _request_network_slot(_NETWORKS_KEY)


@coroutine_with_priority(CoroPriority.FINAL)
async def final_step():
    """Final code generation step to configure optional WiFi features."""
    if CORE.data.get(KEEP_SCAN_RESULTS_KEY, False):
        cg.add(
            cg.RawExpression("wifi::global_wifi_component->set_keep_scan_results(true)")
        )
    elif _get_data().full_scan_results:
        cg.add(
            cg.RawExpression("wifi::global_wifi_component->set_full_scan_results(true)")
        )
    if CORE.data.get(RUNTIME_POWER_SAVE_KEY, False):
        cg.add_define("USE_WIFI_RUNTIME_POWER_SAVE")
    if CORE.data.get(RUNTIME_ROAMING_SUPPRESSION_KEY, False):
        cg.add_define("USE_WIFI_RUNTIME_ROAMING_SUPPRESSION")
    if CORE.data.get(SCAN_RESULTS_LOCK_KEY):
        cg.add_define("USE_WIFI_SCAN_RESULTS_LOCK")

    network_count = cg.get_slot_count(NETWORK_COUNT_DEFINE)
    if network_count > MAX_WIFI_NETWORKS:
        raise EsphomeError(
            f"wifi networks and requested network slots add up to {network_count}, "
            f"more than the {MAX_WIFI_NETWORKS} allowed"
        )


@automation.register_action(
    "wifi.configure",
    WiFiConfigureAction,
    cv.Schema(
        {
            cv.Required(CONF_SSID): cv.sensitive(cv.templatable(cv.ssid)),
            cv.Required(CONF_PASSWORD): cv.sensitive(cv.templatable(validate_password)),
            cv.Optional(CONF_SAVE, default=True): cv.templatable(cv.boolean),
            cv.Optional(CONF_TIMEOUT, default="30000ms"): cv.templatable(
                cv.positive_time_period_milliseconds
            ),
            cv.Optional(CONF_ON_CONNECT): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
        }
    ),
    synchronous=False,
)
async def wifi_set_sta_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    ssid = await cg.templatable(config[CONF_SSID], args, cg.std_string)
    password = await cg.templatable(config[CONF_PASSWORD], args, cg.std_string)
    save = await cg.templatable(config[CONF_SAVE], args, cg.bool_)
    timeout = await cg.templatable(config.get(CONF_TIMEOUT), args, cg.uint32)
    cg.add(var.set_ssid(ssid))
    cg.add(var.set_password(password))
    cg.add(var.set_save(save))
    cg.add(var.set_connection_timeout(timeout))
    for conf_key, setter in (
        (CONF_ON_CONNECT, var.set_on_connect),
        (CONF_ON_ERROR, var.set_on_error),
    ):
        if (conf := config.get(conf_key)) is not None:
            cg.add(setter(await automation.build_trigger_callback([], conf, params=[])))
    await cg.register_component(var, config)
    return var


FILTER_SOURCE_FILES = filter_source_files_from_platform(
    {
        "wifi_component_esp_idf.cpp": {
            PlatformFramework.ESP32_IDF,
            PlatformFramework.ESP32_ARDUINO,
        },
        "wifi_component_esp8266.cpp": {PlatformFramework.ESP8266_ARDUINO},
        "wifi_component_libretiny.cpp": {
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
        "wifi_component_pico_w.cpp": {PlatformFramework.RP2_ARDUINO},
    }
)


def _placeholder_wifi_credentials(config: ConfigType) -> list[str]:
    """Return human-readable locations where the dashboard's placeholder wifi
    values still appear. Empty list means no placeholders were found.
    """
    placeholders: list[str] = []
    wifi_conf = config.get(DOMAIN)
    if not wifi_conf:
        return placeholders

    for idx, network in enumerate(wifi_conf.get(CONF_NETWORKS, [])):
        ssid = network.get(CONF_SSID)
        if isinstance(ssid, str) and ssid == PLACEHOLDER_WIFI_SSID:
            placeholders.append(f"wifi.networks[{idx}].ssid")

    ap_conf = wifi_conf.get(CONF_AP)
    if ap_conf:
        ap_ssid = ap_conf.get(CONF_SSID)
        if isinstance(ap_ssid, str) and ap_ssid == PLACEHOLDER_WIFI_SSID:
            placeholders.append("wifi.ap.ssid")

    return placeholders


def check_placeholder_credentials(config: ConfigType) -> None:
    """Raise EsphomeError if any wifi credential is the dashboard placeholder.

    Call only at compile time. NEVER from CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA,
    or any path reached by `esphome config`; device-builder relies on
    validation passing with the placeholders still in place.
    """
    locations = _placeholder_wifi_credentials(config)
    if not locations:
        return
    formatted = ", ".join(locations)
    raise EsphomeError(
        f"wifi configuration still contains the dashboard placeholder value "
        f"'{PLACEHOLDER_WIFI_SSID}' at: {formatted}. "
        f"Open secrets.yaml and replace 'wifi_ssid' (and 'wifi_password') "
        f"with your real wifi credentials before flashing."
    )

from dataclasses import dataclass
import logging

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import spi
from esphome.components.network import (
    add_use_address,
    get_network_priority,
    get_priority_interfaces_from_full_config,
    interface_tcp_window_limit,
    ipv4_enabled,
    limit_tcp_window_to_receive_buffer,
    require_ipv4,
)
from esphome.config_helpers import (
    filter_source_files_from_defines,
    filter_source_files_from_platform,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_CLK_PIN,
    CONF_CS_PIN,
    CONF_DNS1,
    CONF_DNS2,
    CONF_DOMAIN,
    CONF_ENABLE_ON_BOOT,
    CONF_GATEWAY,
    CONF_ID,
    CONF_INTERRUPT_PIN,
    CONF_MAC_ADDRESS,
    CONF_MANUAL_IP,
    CONF_MISO_PIN,
    CONF_MODE,
    CONF_MOSI_PIN,
    CONF_NUMBER,
    CONF_ON_CONNECT,
    CONF_ON_DISCONNECT,
    CONF_PAGE_ID,
    CONF_PIN,
    CONF_POLLING_INTERVAL,
    CONF_RESET_PIN,
    CONF_SPI,
    CONF_SPI_ID,
    CONF_STATIC_IP,
    CONF_SUBNET,
    CONF_TYPE,
    CONF_USE_ADDRESS,
    CONF_VALUE,
    CONF_WIFI,
    Platform,
    PlatformFramework,
)
from esphome.core import (
    CORE,
    CoroPriority,
    EsphomeError,
    TimePeriodMilliseconds,
    coroutine_with_priority,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

AUTO_LOAD = ["network"]
_LOGGER = logging.getLogger(__name__)
DOMAIN = "ethernet"

# Key for tracking configured ethernet type
ETHERNET_TYPE_KEY = "ethernet_type"

_request_ip_state_slot = cg.slot_counter("ESPHOME_ETHERNET_IP_STATE_LISTENERS")
_request_connect_state_slot = cg.slot_counter(
    "ESPHOME_ETHERNET_CONNECT_STATE_LISTENERS"
)


def request_ip_state_listener() -> None:
    """Reserve an IP state callback slot; call once per callback from to_code."""
    cg.add_define("USE_ETHERNET_IP_STATE_LISTENERS")
    _request_ip_state_slot()


def request_ethernet_ip_state_listener() -> None:
    """Deprecated alias of request_ip_state_listener(), removed in 2027.7.0."""
    _LOGGER.warning(
        "ethernet.request_ethernet_ip_state_listener() is deprecated and will be removed in 2027.7.0; "
        "use ethernet.request_ip_state_listener()"
    )
    request_ip_state_listener()


def request_connect_state_listener() -> None:
    """Reserve a connect state callback slot; call once per callback from to_code."""
    cg.add_define("USE_ETHERNET_CONNECT_STATE_LISTENERS")
    _request_connect_state_slot()


async def register_connect_state_listener(listener: cg.MockObj) -> None:
    """Deprecated, removed in 2027.7.0: call request_connect_state_listener() in
    to_code and add_connect_state_callback() in setup() instead."""
    _LOGGER.warning(
        "ethernet.register_connect_state_listener() is deprecated and will be removed in "
        "2027.7.0; call ethernet.request_connect_state_listener() in to_code and "
        "add_connect_state_callback() in setup() instead"
    )
    request_connect_state_listener()
    ethernet = await cg.get_variable(CORE.config[DOMAIN][CONF_ID])
    cg.add(ethernet.add_connect_state_listener(listener))


# RMII pins that are hardcoded on ESP32 classic and cannot be changed
# These pins are used by the internal Ethernet MAC when using RMII PHYs
ESP32_RMII_FIXED_PINS = {
    19: "EMAC_TXD0",
    21: "EMAC_TX_EN",
    22: "EMAC_TXD1",
    25: "EMAC_RXD0",
    26: "EMAC_RXD1",
    27: "EMAC_RX_CRS_DV",
}

CONF_RMII_PINS = "rmii_pins"

# RMII data signals of the ESP32-P4, in the order set_rmii_data_pins() takes them:
# (function name, ESP-IDF default pad, every pad the IO_MUX can route the signal to,
# as listed in ESP-IDF's esp32p4/emac_periph.c)
ESP32P4_RMII_DATA_SIGNALS = {
    "tx_en": ("EMAC_TX_EN", 49, (33, 40, 49)),
    "txd0": ("EMAC_TXD0", 34, (34, 41)),
    "txd1": ("EMAC_TXD1", 35, (35, 42)),
    "crs_dv": ("EMAC_RX_CRS_DV", 28, (28, 45, 51)),
    "rxd0": ("EMAC_RXD0", 29, (29, 46, 52)),
    "rxd1": ("EMAC_RXD1", 30, (30, 47, 53)),
}
# The input signals; the others are outputs
_RMII_INPUT_SIGNALS = ("crs_dv", "rxd0", "rxd1")

# RMII pins ESP-IDF uses on the ESP32-P4 when rmii_pins is not set
ESP32P4_RMII_DEFAULT_PINS = {
    default: name for name, default, _ in ESP32P4_RMII_DATA_SIGNALS.values()
}

ethernet_ns = cg.esphome_ns.namespace("ethernet")
PHYRegister = ethernet_ns.struct("PHYRegister")
CONF_PHY_ADDR = "phy_addr"
CONF_MDC_PIN = "mdc_pin"
CONF_MDIO_PIN = "mdio_pin"
CONF_CLK = "clk"
CONF_CLK_MODE = "clk_mode"
CONF_POWER_PIN = "power_pin"
CONF_PHY_REGISTERS = "phy_registers"

CONF_INTERFACE = "interface"

CONF_CLOCK_SPEED = "clock_speed"
CONF_ON_LINK_DETECTED = "on_link_detected"

EthernetType = ethernet_ns.enum("EthernetType")
ETHERNET_TYPES = EthernetType.options(
    "LAN8720",
    "RTL8201",
    "DP83848",
    "IP101",
    "JL1101",
    "KSZ8081",
    "KSZ8081RNA",
    "W5100",
    "W5500",
    "OPENETH",
    "DM9051",
    "LAN8670",
    "ENC28J60",
    "W6100",
    "W6300",
    "GENERIC",
    "YT8531",
    "CH390",
    "KSZ8851SNL",
    "USB",
    prefix="ETHERNET_TYPE_",
)

# PHY types that need compile-time defines for conditional compilation
# Each RMII PHY type gets a define so unused PHY drivers are excluded by the linker
_PHY_TYPE_TO_DEFINE = {
    "LAN8720": "USE_ETHERNET_LAN8720",
    "RTL8201": "USE_ETHERNET_RTL8201",
    "DP83848": "USE_ETHERNET_DP83848",
    "IP101": "USE_ETHERNET_IP101",
    "JL1101": "USE_ETHERNET_JL1101",
    "KSZ8081": "USE_ETHERNET_KSZ8081",
    "KSZ8081RNA": "USE_ETHERNET_KSZ8081",
    "W5100": "USE_ETHERNET_W5100",
    "W5500": "USE_ETHERNET_W5500",
    "DM9051": "USE_ETHERNET_DM9051",
    "LAN8670": "USE_ETHERNET_LAN8670",
    "ENC28J60": "USE_ETHERNET_ENC28J60",
    "W6100": "USE_ETHERNET_W6100",
    "W6300": "USE_ETHERNET_W6300",
    "GENERIC": "USE_ETHERNET_GENERIC",
    "YT8531": "USE_ETHERNET_YT8531",
    "CH390": "USE_ETHERNET_CH390",
    "KSZ8851SNL": "USE_ETHERNET_KSZ8851SNL",
    "USB": "USE_ETHERNET_USB",
}


@dataclass(frozen=True)
class IDFRegistryComponent:
    """An ESP-IDF component from the Espressif Component Registry."""

    name: str
    version: str
    # Set when arduino-esp32 requires an older release than ESP-IDF builds use
    arduino_version: str | None = None


# IDF 6.0 moved per-chip PHY/MAC drivers to the Espressif Component Registry.
_IDF6_ETHERNET_COMPONENTS: dict[str, IDFRegistryComponent] = {
    "LAN8720": IDFRegistryComponent("espressif/lan87xx", "1.1.0"),
    "RTL8201": IDFRegistryComponent("espressif/rtl8201", "1.1.0"),
    "DP83848": IDFRegistryComponent("espressif/dp83848", "1.1.0"),
    "IP101": IDFRegistryComponent("espressif/ip101", "1.1.0"),
    "KSZ8081": IDFRegistryComponent("espressif/ksz80xx", "1.1.0"),
    "KSZ8081RNA": IDFRegistryComponent("espressif/ksz80xx", "1.1.0"),
    # arduino-esp32 4.x requires espressif/w5500 ^1.0.1
    "W5500": IDFRegistryComponent("espressif/w5500", "2.0.1", arduino_version="1.0.1"),
    "DM9051": IDFRegistryComponent("espressif/dm9051", "1.1.1"),
    "ENC28J60": IDFRegistryComponent("espressif/enc28j60", "1.1.0"),
    "LAN8670": IDFRegistryComponent("espressif/lan867x", "2.1.0"),
    "CH390": IDFRegistryComponent("espressif/ch390", "0.4.1"),
    "KSZ8851SNL": IDFRegistryComponent("espressif/ksz8851snl", "1.2.0"),
}

# These types are always external IDF components (never built-in to ESP-IDF)
_ALWAYS_EXTERNAL_IDF_COMPONENTS = {"LAN8670", "ENC28J60", "CH390"}

# ESP32-only SPI ethernet types (W5100 is RP2040-only, no ESP-IDF driver)
SPI_ETHERNET_TYPES = {"W5500", "DM9051", "ENC28J60", "CH390", "KSZ8851SNL"}
# Receive buffer of each chip as its ESP-IDF driver sets it up; without flow control a
# burst that does not fit is dropped
SPI_RX_BUFFER_SIZES = {
    "W5500": 16384,
    "DM9051": 13312,
    "CH390": 13312,
    "KSZ8851SNL": 12288,
    "ENC28J60": 6144,
}
# RP2 SPI and PIO QSPI ethernet types. Applies to the whole RP2 family
# (RP2040 and RP2350); the chip-specific W5100 caveat in the comment above
# is about ESP-IDF driver coverage, not the RP2 platform.
RP2_ETHERNET_TYPES = {"W5100", "W5500", "W6100", "W6300", "ENC28J60"}
# Every type RP2 accepts, including USB NCM
_RP2_ALL_ETHERNET_TYPES = RP2_ETHERNET_TYPES | {"USB"}
_RP2_ETHERNET_LIBRARIES = {
    "W5100": "lwIP_w5100",
    "W5500": "lwIP_w5500",
    "ENC28J60": "lwIP_enc28j60",
    "W6100": "lwIP_w6100",
    "W6300": "lwIP_w6300",
    "USB": "lwIP_USB_NCM",
}
SPI_ETHERNET_DEFAULT_POLLING_INTERVAL = TimePeriodMilliseconds(milliseconds=10)

emac_rmii_clock_mode_t = cg.global_ns.enum("emac_rmii_clock_mode_t")

CLK_MODES = emac_rmii_clock_mode_t.options("CLK_EXT_IN", "CLK_OUT", prefix="EMAC_")

spi_host_device_t = cg.global_ns.enum("spi_host_device_t")

# Must match the member initializers in ethernet_component.h; setters are skipped
# when the config already equals them.
DEFAULT_SPI_INTERFACE = "spi2"
DEFAULT_PHY_ADDR = 0
DEFAULT_MDC_PIN = 23
DEFAULT_MDIO_PIN = 18
DEFAULT_CLK_MODE = "CLK_EXT_IN"
DEFAULT_CLK_PIN = 0

SPI_INTERFACE_MAP = {
    "spi2": spi_host_device_t.SPI2_HOST,
    "spi3": spi_host_device_t.SPI3_HOST,
}

MANUAL_IP_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_STATIC_IP): cv.ipv4address,
        cv.Required(CONF_GATEWAY): cv.ipv4address,
        cv.Required(CONF_SUBNET): cv.ipv4address,
        cv.Optional(CONF_DNS1, default="0.0.0.0"): cv.ipv4address,
        cv.Optional(CONF_DNS2, default="0.0.0.0"): cv.ipv4address,
    }
)

EthernetComponent = ethernet_ns.class_("EthernetComponent", cg.Component)


def request_manual_ip_setter() -> None:
    """Compile in EthernetComponent::set_manual_ip() for addresses chosen at runtime.

    Call from to_code(); the caller sets the address before Ethernet setup.
    """
    if (config := CORE.config.get(DOMAIN)) is None:
        raise EsphomeError("set_manual_ip() requires ethernet")
    if CONF_MANUAL_IP in config:
        raise EsphomeError("set_manual_ip() cannot be combined with ethernet.manual_ip")
    if not ipv4_enabled():
        raise EsphomeError("set_manual_ip() requires IPv4")
    cg.add_define("USE_ETHERNET_MANUAL_IP_SETTER")


# Options that come from the referenced spi bus when spi_id is set
_SPI_BUS_PROVIDED_OPTIONS = (
    CONF_CLK_PIN,
    CONF_MOSI_PIN,
    CONF_MISO_PIN,
    CONF_INTERFACE,
)


def _validate_spi_bus(config: ConfigType) -> ConfigType:
    """Cross-validate spi_id against the options the referenced bus provides."""
    if CONF_SPI_ID in config:
        for key in _SPI_BUS_PROVIDED_OPTIONS:
            if key in config:
                raise cv.Invalid(
                    f"'{key}' cannot be used together with '{CONF_SPI_ID}'; "
                    f"it comes from the referenced 'spi:' bus.",
                    path=[key],
                )
    else:
        for key in (CONF_CLK_PIN, CONF_MOSI_PIN, CONF_MISO_PIN):
            if key not in config:
                raise cv.Invalid(
                    f"'{key}' is a required option when '{CONF_SPI_ID}' is not set.",
                    path=[key],
                )
    return config


def _validate_spi_interface(config: ConfigType) -> ConfigType:
    """Set default SPI interface or validate user choice against the variant."""
    if not CORE.is_esp32:
        return config
    if CONF_SPI_ID in config:
        # The interface comes from the referenced spi bus; don't set a default.
        return config
    from esphome.components.esp32 import VARIANT_ESP32, get_esp32_variant
    from esphome.components.spi import get_hw_interface_list

    has_spi3 = "spi3" in sum(get_hw_interface_list(), [])
    if CONF_INTERFACE not in config:
        # Only classic ESP32 defaults to spi3; all others default to spi2
        config[CONF_INTERFACE] = (
            "spi3" if get_esp32_variant() == VARIANT_ESP32 else "spi2"
        )
    elif config[CONF_INTERFACE] == "spi3" and not has_spi3:
        raise cv.Invalid("Interface 'spi3' is not available on this variant.")
    return config


def _validate_link_detect(config: ConfigType) -> None:
    """on_link_detected probes a W5500 on a shared spi bus while the driver is not installed."""
    if CONF_ON_LINK_DETECTED not in config:
        return
    if not CORE.is_esp32 or config[CONF_TYPE] != "W5500":
        raise cv.Invalid(
            f"'{CONF_ON_LINK_DETECTED}' is only supported for W5500 on ESP32.",
            path=[CONF_ON_LINK_DETECTED],
        )
    if CONF_SPI_ID not in config:
        raise cv.Invalid(
            f"'{CONF_ON_LINK_DETECTED}' requires '{CONF_SPI_ID}'.",
            path=[CONF_ON_LINK_DETECTED],
        )
    if config[CONF_ENABLE_ON_BOOT]:
        raise cv.Invalid(
            f"'{CONF_ON_LINK_DETECTED}' requires '{CONF_ENABLE_ON_BOOT}: false'; "
            "the link is only probed until Ethernet is first enabled.",
            path=[CONF_ON_LINK_DETECTED],
        )


def _validate(config: ConfigType) -> ConfigType:
    _validate_link_detect(config)
    if CONF_USE_ADDRESS not in config:
        if CONF_MANUAL_IP in config:
            use_address = str(config[CONF_MANUAL_IP][CONF_STATIC_IP])
        else:
            use_address = CORE.name + config[CONF_DOMAIN]
        config[CONF_USE_ADDRESS] = use_address

    if CORE.is_esp32:
        if config[CONF_TYPE] in SPI_ETHERNET_TYPES:
            limit_tcp_window_to_receive_buffer(SPI_RX_BUFFER_SIZES[config[CONF_TYPE]])
            # ENC28J60 driver does not support polling mode - interrupt is required
            if config[CONF_TYPE] == "ENC28J60":
                if CONF_POLLING_INTERVAL in config:
                    raise cv.Invalid(
                        f"'{CONF_POLLING_INTERVAL}' is not supported for ENC28J60. "
                        f"'{CONF_INTERRUPT_PIN}' is required."
                    )
                if CONF_INTERRUPT_PIN not in config:
                    raise cv.Invalid(
                        f"'{CONF_INTERRUPT_PIN}' is a required option for ENC28J60."
                    )
            else:
                if CONF_POLLING_INTERVAL in config and CONF_INTERRUPT_PIN in config:
                    raise cv.Invalid(
                        f"Cannot specify more than one of {CONF_INTERRUPT_PIN}, {CONF_POLLING_INTERVAL}"
                    )
                if (
                    CONF_POLLING_INTERVAL not in config
                    and CONF_INTERRUPT_PIN not in config
                ):
                    config[CONF_POLLING_INTERVAL] = (
                        SPI_ETHERNET_DEFAULT_POLLING_INTERVAL
                    )
        elif config[CONF_TYPE] in ("GENERIC", "YT8531"):
            from esphome.components.esp32 import (
                VARIANT_ESP32S31,
                get_esp32_variant,
                require_idf_version,
            )

            eth_type = config[CONF_TYPE]
            variant = get_esp32_variant()
            if variant != VARIANT_ESP32S31:
                raise cv.Invalid(
                    f"The '{eth_type}' (RGMII) PHY is only supported on gigabit-capable "
                    f"variants (ESP32-S31), not {variant}"
                )
            require_idf_version(cv.Version(6, 0, 0), f"The '{eth_type}' (RGMII) PHY")(
                config
            )
        elif config[CONF_TYPE] != "OPENETH":
            from esphome.components.esp32 import (
                VARIANT_ESP32,
                VARIANT_ESP32P4,
                get_esp32_variant,
            )

            variant = get_esp32_variant()
            if variant not in (VARIANT_ESP32, VARIANT_ESP32P4):
                raise cv.Invalid(
                    f"{config[CONF_TYPE]} PHY requires RMII interface and is only supported "
                    f"on ESP32 classic and ESP32-P4, not {variant}"
                )
            if CONF_RMII_PINS in config and variant != VARIANT_ESP32P4:
                raise cv.Invalid(
                    f"'{CONF_RMII_PINS}' is only supported on the ESP32-P4; the "
                    f"RMII data pins of the {variant} cannot be changed",
                    path=[CONF_RMII_PINS],
                )
    elif CORE.is_rp2 and config[CONF_TYPE] not in _RP2_ALL_ETHERNET_TYPES:
        raise cv.Invalid(
            f"Only {', '.join(sorted(_RP2_ALL_ETHERNET_TYPES))} are supported on the RP2 "
            f"platform, not {config[CONF_TYPE]}"
        )
    return config


BASE_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(EthernetComponent),
        cv.Optional(CONF_MANUAL_IP, visibility=cv.Visibility.ADVANCED): cv.All(
            MANUAL_IP_SCHEMA, require_ipv4(DOMAIN, CONF_MANUAL_IP)
        ),
        cv.Optional(CONF_DOMAIN, default=".local"): cv.domain_name,
        cv.Optional(CONF_USE_ADDRESS): cv.string_strict,
        cv.Optional(CONF_MAC_ADDRESS): cv.mac_address,
        cv.Optional(CONF_ENABLE_ON_BOOT, default=True): cv.boolean,
        cv.Optional(CONF_ON_CONNECT): automation.validate_automation(single=True),
        cv.Optional(CONF_ON_DISCONNECT): automation.validate_automation(single=True),
        cv.Optional(CONF_ON_LINK_DETECTED): automation.validate_automation(single=True),
    }
).extend(cv.COMPONENT_SCHEMA)

PHY_REGISTER_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ADDRESS): cv.hex_int,
        cv.Required(CONF_VALUE): cv.hex_int,
        cv.Optional(CONF_PAGE_ID): cv.hex_int,
    }
)
CLK_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_MODE): cv.enum(CLK_MODES, upper=True, space="_"),
        cv.Required(CONF_PIN): pins.internal_gpio_pin_number,
    }
)


def _rmii_data_pin(signal: str) -> cv.All:
    name, _, pads = ESP32P4_RMII_DATA_SIGNALS[signal]
    pin_number = (
        pins.internal_gpio_input_pin_number
        if signal in _RMII_INPUT_SIGNALS
        else pins.internal_gpio_output_pin_number
    )

    def check_pad(value: int) -> int:
        if value not in pads:
            raise cv.Invalid(
                f"{name} can only use "
                + ", ".join(f"GPIO{pad}" for pad in pads)
                + f" on the ESP32-P4, not GPIO{value}"
            )
        return value

    # The pin validator stays first in cv.All so the language schema shows a pin
    return cv.All(pin_number, check_pad)


RMII_PINS_SCHEMA = cv.Schema(
    {
        cv.Optional(signal): _rmii_data_pin(signal)
        for signal in ESP32P4_RMII_DATA_SIGNALS
    }
)


def _rmii_data_pins(rmii_pins: ConfigType) -> list[int]:
    """All six RMII pins in set_rmii_data_pins() order, ESP-IDF's pad for any not set."""
    return [
        rmii_pins.get(signal, default)
        for signal, (_, default, _) in ESP32P4_RMII_DATA_SIGNALS.items()
    ]


RMII_SCHEMA = cv.All(
    BASE_SCHEMA.extend(
        cv.Schema(
            {
                cv.Required(CONF_MDC_PIN): pins.internal_gpio_output_pin_number,
                cv.Required(CONF_MDIO_PIN): pins.internal_gpio_output_pin_number,
                # Removed in 2026.11.0 - kept to provide helpful error message
                # Remove before 2027.5.0
                cv.Optional(CONF_CLK_MODE): cv.invalid(
                    "The 'clk_mode' option has been removed in ESPHome 2026.11.0.\n"
                    "Replace it with a 'clk:' block containing 'mode:' and 'pin:':\n"
                    "  GPIO0_IN   -> mode: CLK_EXT_IN, pin: GPIO0\n"
                    "  GPIO0_OUT  -> mode: CLK_OUT, pin: GPIO0\n"
                    "  GPIO16_OUT -> mode: CLK_OUT, pin: GPIO16\n"
                    "  GPIO17_OUT -> mode: CLK_OUT, pin: GPIO17"
                ),
                cv.Required(CONF_CLK): CLK_SCHEMA,
                cv.Optional(CONF_PHY_ADDR, default=DEFAULT_PHY_ADDR): cv.int_range(
                    min=0, max=31
                ),
                cv.Optional(CONF_POWER_PIN): pins.internal_gpio_output_pin_number,
                cv.Optional(CONF_PHY_REGISTERS): cv.ensure_list(PHY_REGISTER_SCHEMA),
                cv.Optional(CONF_RMII_PINS): RMII_PINS_SCHEMA,
            }
        )
    ),
    cv.only_on([Platform.ESP32]),
)

# Generic IEEE 802.3 PHY over the internal EMAC RGMII interface (e.g. ESP32-S31).
# RGMII data pins come from the IDF per-target default config.
GENERIC_SCHEMA = cv.All(
    BASE_SCHEMA.extend(
        cv.Schema(
            {
                cv.Required(CONF_MDC_PIN): pins.internal_gpio_output_pin_number,
                cv.Required(CONF_MDIO_PIN): pins.internal_gpio_output_pin_number,
                cv.Optional(CONF_PHY_ADDR, default=DEFAULT_PHY_ADDR): cv.int_range(
                    min=0, max=31
                ),
                cv.Optional(CONF_POWER_PIN): pins.internal_gpio_output_pin_number,
                cv.Optional(CONF_PHY_REGISTERS): cv.ensure_list(PHY_REGISTER_SCHEMA),
            }
        )
    ),
    cv.only_on([Platform.ESP32]),
)


def _spi_schema(default_clock: str = "26.67MHz", max_clock: int = int(80e6)) -> cv.All:
    return cv.All(
        BASE_SCHEMA.extend(
            cv.Schema(
                {
                    # clk/mosi/miso are required unless spi_id is set; enforced
                    # by _validate_spi_bus below.
                    cv.Optional(CONF_CLK_PIN): pins.internal_gpio_output_pin_number,
                    cv.Optional(CONF_MISO_PIN): pins.internal_gpio_input_pin_number,
                    cv.Optional(CONF_MOSI_PIN): pins.internal_gpio_output_pin_number,
                    cv.Optional(CONF_SPI_ID): cv.All(
                        cv.only_on_esp32, cv.use_id(spi.SPIComponent)
                    ),
                    cv.Required(CONF_CS_PIN): pins.internal_gpio_output_pin_number,
                    cv.Optional(
                        CONF_INTERRUPT_PIN
                    ): pins.internal_gpio_input_pin_number,
                    cv.Optional(CONF_RESET_PIN): pins.internal_gpio_output_pin_number,
                    cv.SplitDefault(CONF_CLOCK_SPEED, esp32=default_clock): cv.All(
                        cv.only_on_esp32,
                        cv.frequency,
                        cv.int_range(int(8e6), max_clock),
                    ),
                    cv.Optional(CONF_INTERFACE): cv.All(
                        cv.only_on_esp32,
                        cv.one_of(*SPI_INTERFACE_MAP.keys(), lower=True),
                    ),
                    # Set default value (SPI_ETHERNET_DEFAULT_POLLING_INTERVAL) at _validate()
                    cv.Optional(CONF_POLLING_INTERVAL): cv.All(
                        cv.only_on_esp32,
                        cv.time_period_range(
                            cv.positive_time_period_milliseconds, min="1ms"
                        ),
                    ),
                }
            ),
        ),
        cv.only_on([Platform.ESP32, Platform.RP2]),
        _validate_spi_bus,
        _validate_spi_interface,
    )


SPI_SCHEMA = _spi_schema()

# The ENC28J60's SCK maximum is 20 MHz, so the shared 26.67 MHz default is out
# of spec for it and makes the driver's CS hold time helper compute no hold
SPI_SCHEMA_ENC28J60 = _spi_schema(default_clock="20MHz", max_clock=int(20e6))

# The CH390H/D rates SCK at 50 MHz typical and 72 MHz maximum with VDDIO at 3.3V,
# so the shared 80 MHz ceiling is out of spec while the 26.67 MHz default is not.
# CH390 datasheet v1.8, tables 9-4 and 9-5:
# https://www.wch-ic.com/downloads/CH390DS1_PDF.html
SPI_SCHEMA_CH390 = _spi_schema(max_clock=int(72e6))

# The KSZ8851SNL rates fSCLK at 40 MHz maximum, so the shared 80 MHz ceiling is
# out of spec while the 26.67 MHz default is not. KSZ8851SNL/SNLI datasheet
# DS00002381C, table 7-1:
# https://ww1.microchip.com/downloads/aemDocuments/documents/UNG/ProductDocuments/DataSheets/KSZ8851SNL-Single-Port-Ethernet-Controller-with-SPI-DS00002381C.pdf
SPI_SCHEMA_KSZ8851SNL = _spi_schema(max_clock=int(40e6))

CONFIG_SCHEMA = cv.All(
    cv.typed_schema(
        {
            "LAN8720": RMII_SCHEMA,
            "RTL8201": RMII_SCHEMA,
            "DP83848": RMII_SCHEMA,
            "IP101": RMII_SCHEMA,
            "JL1101": RMII_SCHEMA,
            "KSZ8081": RMII_SCHEMA,
            "KSZ8081RNA": RMII_SCHEMA,
            "W5100": cv.All(SPI_SCHEMA, cv.only_on([Platform.RP2])),
            "W5500": SPI_SCHEMA,
            "OPENETH": cv.All(BASE_SCHEMA, cv.only_on([Platform.ESP32])),
            "DM9051": SPI_SCHEMA,
            "CH390": SPI_SCHEMA_CH390,
            "KSZ8851SNL": SPI_SCHEMA_KSZ8851SNL,
            "ENC28J60": SPI_SCHEMA_ENC28J60,
            "W6100": cv.All(SPI_SCHEMA, cv.only_on([Platform.RP2])),
            "W6300": cv.All(SPI_SCHEMA, cv.only_on([Platform.RP2])),
            "LAN8670": RMII_SCHEMA,
            "GENERIC": GENERIC_SCHEMA,
            "YT8531": GENERIC_SCHEMA,
            "USB": cv.All(BASE_SCHEMA, cv.only_on([Platform.RP2])),
        },
        upper=True,
    ),
    _validate,
)


def _final_validate_wifi(config: ConfigType) -> None:
    """A wifi station competes with ethernet for the primary interface, so both must be in network: priority:."""
    full_config = fv.full_config.get()
    if (wifi_config := full_config.get(CONF_WIFI)) is None:
        return

    from esphome.components.wifi import wifi_stays_ap_only

    if wifi_stays_ap_only(wifi_config, full_config):
        return  # an access point does not claim the primary interface

    priority_ifaces = get_priority_interfaces_from_full_config(full_config)
    if missing := [i for i in (DOMAIN, CONF_WIFI) if i not in priority_ifaces]:
        raise cv.Invalid(
            "When ethernet and a wifi station are used together, 'network: priority:' "
            f"must list both interfaces; missing: {', '.join(missing)}"
        )


def _final_validate_spi(config: ConfigType) -> None:
    if not CORE.is_esp32:
        return  # SPI interface validation is ESP32-only
    if config[CONF_TYPE] not in SPI_ETHERNET_TYPES:
        return
    from esphome.components.spi import CONF_INTERFACE_INDEX, get_spi_interface

    if CONF_SPI_ID in config:
        # Sharing the bus: the standard spi device schema enforces that the
        # referenced bus declares both data lines. The IDF ethernet drivers
        # additionally need a hardware host, which shows as an interface index
        # on the validated bus config.
        spi.final_validate_device_schema(
            "ethernet", require_mosi=True, require_miso=True
        )(config)
        cv.Schema(
            {
                cv.Required(CONF_SPI_ID): fv.id_declaration_match_schema(
                    {
                        cv.Required(
                            CONF_INTERFACE_INDEX,
                            msg="Component ethernet requires this spi bus to use "
                            "a hardware interface",
                        ): cv.valid
                    }
                )
            },
            extra=cv.ALLOW_EXTRA,
        )(config)
        return

    if spi_configs := fv.full_config.get().get(CONF_SPI):
        # get_spi_interface() returns strings like "SPI2_HOST"
        spi_host = f"{config[CONF_INTERFACE].upper()}_HOST"
        for spi_conf in spi_configs:
            if (index := spi_conf.get(CONF_INTERFACE_INDEX)) is not None:
                interface = get_spi_interface(index)
                if interface == spi_host:
                    raise cv.Invalid(
                        f"The `ethernet` and `spi` components are both using interface '{interface}'. "
                        f"To use {config[CONF_TYPE]}, change the `interface` on either `ethernet:` or `spi:`."
                    )


def _manual_ip_table(config: ConfigType) -> list[int]:
    """Pack manual_ip in the ETHERNET_MANUAL_IP layout."""
    keys = (CONF_STATIC_IP, CONF_GATEWAY, CONF_SUBNET, CONF_DNS1, CONF_DNS2)
    return [octet for key in keys for octet in config[key].packed]


def phy_register(address: int, value: int, page: int) -> cg.StructInitializer:
    return cg.StructInitializer(
        PHYRegister,
        ("address", address),
        ("value", value),
        ("page", page),
    )


def _add_phy_registers(var: cg.MockObj, config: ConfigType) -> None:
    if not (registers := config.get(CONF_PHY_REGISTERS)):
        return
    cg.add_define("ESPHOME_ETHERNET_PHY_REGISTER_COUNT", len(registers))
    for register_value in registers:
        reg = phy_register(
            register_value.get(CONF_ADDRESS),
            register_value.get(CONF_VALUE),
            register_value.get(CONF_PAGE_ID),
        )
        cg.add(var.add_phy_register(reg))


@coroutine_with_priority(CoroPriority.COMMUNICATION)
async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])

    # Apply network priority before register_component (which emits the user's
    # explicit setup_priority: if set) so that, as in wifi, an explicit
    # setup_priority: still wins over the network-priority-derived value.
    prio = get_network_priority("ethernet")
    if prio is not None:
        cg.set_setup_priority(var, prio)

    await cg.register_component(var, config)

    if CORE.is_esp32:
        await _to_code_esp32(var, config)
    elif CORE.is_rp2:
        await _to_code_rp2040(var, config)

    cg.add(var.set_type(ETHERNET_TYPES[config[CONF_TYPE]]))
    add_use_address(var, config[CONF_USE_ADDRESS])
    # enable_on_boot defaults to true in C++ - only set if false
    if not config[CONF_ENABLE_ON_BOOT]:
        cg.add(var.set_enable_on_boot(False))
    CORE.data.setdefault(DOMAIN, {})[ETHERNET_TYPE_KEY] = config[CONF_TYPE]

    if CONF_MANUAL_IP in config:
        cg.add_define("USE_ETHERNET_MANUAL_IP")
        cg.extern_progmem_array(
            "esphome::ethernet::ETHERNET_MANUAL_IP",
            cg.uint8,
            _manual_ip_table(config[CONF_MANUAL_IP]),
        )

    # Add compile-time define for PHY types with specific code
    if phy_define := _PHY_TYPE_TO_DEFINE.get(config[CONF_TYPE]):
        cg.add_define(phy_define)

    if mac_address := config.get(CONF_MAC_ADDRESS):
        cg.add(var.set_fixed_mac(mac_address.parts))

    cg.add_define("USE_ETHERNET")

    for conf_key, define, setter in (
        (CONF_ON_CONNECT, "USE_ETHERNET_CONNECT_TRIGGER", var.set_on_connect),
        (CONF_ON_DISCONNECT, "USE_ETHERNET_DISCONNECT_TRIGGER", var.set_on_disconnect),
        (
            CONF_ON_LINK_DETECTED,
            "USE_ETHERNET_LINK_DETECT_TRIGGER",
            var.set_on_link_detected,
        ),
    ):
        if (conf := config.get(conf_key)) is not None:
            cg.add_define(define)
            cg.add(setter(await automation.build_trigger_callback([], conf, params=[])))


def _add_mdio_setters(var: cg.MockObj, config: ConfigType) -> None:
    if (phy_addr := config[CONF_PHY_ADDR]) != DEFAULT_PHY_ADDR:
        cg.add(var.set_phy_addr(phy_addr))
    if (mdc_pin := config[CONF_MDC_PIN]) != DEFAULT_MDC_PIN:
        cg.add(var.set_mdc_pin(mdc_pin))
    if (mdio_pin := config[CONF_MDIO_PIN]) != DEFAULT_MDIO_PIN:
        cg.add(var.set_mdio_pin(mdio_pin))


@coroutine_with_priority(CoroPriority.FINAL - 1)
async def _add_arduino_aware_component(component: IDFRegistryComponent) -> None:
    """Pick the driver version once the `framework: components:` entries are registered.

    An ESP-IDF build can add arduino-esp32 there, which CORE.using_arduino does not show.
    """
    from esphome.components.esp32 import ARDUINO_ESP32_COMPONENT_NAME, add_idf_component
    from esphome.components.esp32.const import KEY_COMPONENTS, KEY_ESP32

    components = CORE.data[KEY_ESP32][KEY_COMPONENTS]
    # A version the configuration gives for the driver itself is kept
    if component.name in components:
        return
    arduino_linked = ARDUINO_ESP32_COMPONENT_NAME in components
    add_idf_component(
        name=component.name,
        ref=component.arduino_version if arduino_linked else component.version,
    )


def _add_registry_component(component: IDFRegistryComponent) -> None:
    from esphome.components.esp32 import add_idf_component

    if component.arduino_version is None:
        add_idf_component(name=component.name, ref=component.version)
    elif CORE.using_arduino:
        add_idf_component(name=component.name, ref=component.arduino_version)
    else:
        CORE.add_job(_add_arduino_aware_component, component)


async def _to_code_esp32(var: cg.MockObj, config: ConfigType) -> None:
    from esphome.components.esp32 import (
        add_idf_sdkconfig_option,
        idf_version,
        include_builtin_idf_component,
        request_ethernet,
    )

    if config[CONF_TYPE] in SPI_ETHERNET_TYPES:
        if (spi_id := config.get(CONF_SPI_ID)) is not None:
            # Pins and host come from the shared spi bus.
            await cg.add_variable(var.set_spi_parent, spi_id)
        else:
            cg.add(var.set_clk_pin(config[CONF_CLK_PIN]))
            cg.add(var.set_miso_pin(config[CONF_MISO_PIN]))
            cg.add(var.set_mosi_pin(config[CONF_MOSI_PIN]))
            if (interface := config[CONF_INTERFACE]) != DEFAULT_SPI_INTERFACE:
                cg.add(var.set_interface(SPI_INTERFACE_MAP[interface]))
        cg.add(var.set_cs_pin(config[CONF_CS_PIN]))
        if CONF_INTERRUPT_PIN in config:
            cg.add(var.set_interrupt_pin(config[CONF_INTERRUPT_PIN]))
        else:
            cg.add(var.set_polling_interval(config[CONF_POLLING_INTERVAL]))
        cg.add_optional(var.set_reset_pin, config.get(CONF_RESET_PIN))
        cg.add(var.set_clock_speed(config[CONF_CLOCK_SPEED]))

        cg.add_define("USE_ETHERNET_SPI")
        _limit_tcp_window()

        add_idf_sdkconfig_option("CONFIG_ETH_USE_SPI_ETHERNET", True)
        # CONFIG_ETH_SPI_ETHERNET_{TYPE} Kconfig options were removed in IDF 6.0
        # Types that are never built into IDF ship no Kconfig option at all
        if (
            idf_version() < cv.Version(6, 0, 0)
            and config[CONF_TYPE] not in _ALWAYS_EXTERNAL_IDF_COMPONENTS
        ):
            add_idf_sdkconfig_option(
                f"CONFIG_ETH_SPI_ETHERNET_{config[CONF_TYPE]}", True
            )
    elif config[CONF_TYPE] == "OPENETH":
        cg.add_define("USE_ETHERNET_OPENETH")
        add_idf_sdkconfig_option("CONFIG_ETH_USE_OPENETH", True)
    elif config[CONF_TYPE] in ("GENERIC", "YT8531"):
        # RGMII data pins come from the IDF default config; set MDC/MDIO + PHY addr.
        _add_mdio_setters(var, config)
        cg.add_optional(var.set_power_pin, config.get(CONF_POWER_PIN))
        _add_phy_registers(var, config)
    else:
        _add_mdio_setters(var, config)
        if (clk_mode := config[CONF_CLK][CONF_MODE]) != DEFAULT_CLK_MODE:
            cg.add(var.set_clk_mode(clk_mode))
        if (clk_pin := config[CONF_CLK][CONF_PIN]) != DEFAULT_CLK_PIN:
            cg.add(var.set_clk_pin(clk_pin))
        cg.add_optional(var.set_power_pin, config.get(CONF_POWER_PIN))
        _add_phy_registers(var, config)
        if (rmii_pins := config.get(CONF_RMII_PINS)) is not None:
            cg.add_define("USE_ETHERNET_RMII_DATA_PINS")
            cg.add(var.set_rmii_data_pins(*_rmii_data_pins(rmii_pins)))

    # Register Ethernet with the esp32 sdkconfig reconciler. It disables the
    # WiFi stack and WiFi/BT coexistence only when Ethernet runs without WiFi,
    # so multi-interface configs (network: priority: with both) keep WiFi.
    request_ethernet()

    # Re-enable ESP-IDF's Ethernet driver (excluded by default to save compile time)
    include_builtin_idf_component("esp_eth")

    if config[CONF_TYPE] in _ALWAYS_EXTERNAL_IDF_COMPONENTS:
        _add_registry_component(_IDF6_ETHERNET_COMPONENTS[config[CONF_TYPE]])
    elif idf_version() >= cv.Version(6, 0, 0) and (
        # IDF 6.0 moved per-chip PHY/MAC drivers to the Espressif Component Registry
        component := _IDF6_ETHERNET_COMPONENTS.get(config[CONF_TYPE])
    ):
        _add_registry_component(component)


def _limit_tcp_window() -> None:
    """Lower the window of TCP segments sent from the chip's address in lwIP's output hook."""
    if (limit := interface_tcp_window_limit()) is None:
        return
    if not CORE.using_toolchain_esp_idf:
        # add_src_cmake() is only emitted by the native ESP-IDF build
        _LOGGER.warning(
            "The TCP window over %s is not limited to the chip's receive buffer on the "
            "PlatformIO toolchain; fast senders may lose frames",
            DOMAIN,
        )
        return
    from esphome.components.esp32 import add_src_cmake

    cg.add_define("USE_ETHERNET_TCP_WINDOW_LIMIT", limit)
    # lwIP includes the file named by ESP_IDF_LWIP_HOOK_FILENAME from its default hooks
    add_src_cmake(
        "idf_component_get_property(esphome_lwip_lib lwip COMPONENT_LIB)\n"
        "target_include_directories(${esphome_lwip_lib} PRIVATE "
        '"${CMAKE_CURRENT_SOURCE_DIR}/esphome/components/ethernet")\n'
        "target_compile_definitions(${esphome_lwip_lib} PRIVATE "
        '"ESP_IDF_LWIP_HOOK_FILENAME=\\"ethernet_lwip_hooks.h\\"")\n'
    )


async def _to_code_rp2040(var: cg.MockObj, config: ConfigType) -> None:
    if config[CONF_TYPE] in RP2_ETHERNET_TYPES:
        cg.add(var.set_clk_pin(config[CONF_CLK_PIN]))
        cg.add(var.set_miso_pin(config[CONF_MISO_PIN]))
        cg.add(var.set_mosi_pin(config[CONF_MOSI_PIN]))
        cg.add(var.set_cs_pin(config[CONF_CS_PIN]))
        cg.add_optional(var.set_interrupt_pin, config.get(CONF_INTERRUPT_PIN))
        cg.add_optional(var.set_reset_pin, config.get(CONF_RESET_PIN))

        cg.add_define("USE_ETHERNET_SPI")

    cg.add_library(_RP2_ETHERNET_LIBRARIES[config[CONF_TYPE]], None)


def _final_validate_rmii_pins(config: ConfigType) -> None:
    """Validate that RMII pins are not used by other components."""
    if not CORE.is_esp32:
        return  # RMII validation is ESP32-only
    # Only validate for RMII-based PHYs on ESP32/ESP32P4
    if config[CONF_TYPE] in SPI_ETHERNET_TYPES or config[CONF_TYPE] == "OPENETH":
        return  # SPI and OPENETH don't use RMII

    from esphome.components.esp32 import (
        VARIANT_ESP32,
        VARIANT_ESP32P4,
        get_esp32_variant,
    )

    variant = get_esp32_variant()
    if variant == VARIANT_ESP32:
        rmii_pins = ESP32_RMII_FIXED_PINS
        is_configurable = False
        configured = {}
    elif variant == VARIANT_ESP32P4:
        configured = config.get(CONF_RMII_PINS, {})
        rmii_pins = {
            pin: name
            for pin, (name, _, _) in zip(
                _rmii_data_pins(configured),
                ESP32P4_RMII_DATA_SIGNALS.values(),
                strict=True,
            )
        }
        is_configurable = True
    else:
        return  # No RMII validation needed for other variants

    # Check all used pins against RMII reserved pins
    for pin_list in pins.PIN_SCHEMA_REGISTRY.pins_used.values():
        for pin_path, pin_device, pin_config in pin_list:
            pin_num = pin_config.get(CONF_NUMBER)
            if pin_num not in rmii_pins:
                continue
            # Skip if pin is not directly on ESP, but at some expander (device set to something else than 'None')
            if pin_device is not None:
                continue
            # A pad set in rmii_pins is registered by this component; another use of it
            # is reported by the general check for pins used twice
            if pin_path and pin_path[0] == DOMAIN and pin_num in configured.values():
                continue
            # Found a conflict - show helpful error message
            pin_function = rmii_pins[pin_num]
            component_path = ".".join(str(p) for p in pin_path)
            if is_configurable:
                source = (
                    f"set in '{CONF_RMII_PINS}'"
                    if pin_num in configured.values()
                    else f"by default; '{CONF_RMII_PINS}' can move it"
                )
                error_msg = (
                    f"GPIO{pin_num} is used by Ethernet RMII "
                    f"({pin_function}), {source}. This conflicts with "
                    f"'{component_path}'. Please choose a different GPIO pin for "
                    f"'{component_path}'."
                )
            else:
                error_msg = (
                    f"GPIO{pin_num} is reserved for Ethernet RMII "
                    f"({pin_function}) and cannot be used. This pin is "
                    f"hardcoded by ESP-IDF and cannot be changed when using "
                    f"RMII Ethernet PHYs. Please choose a different GPIO pin "
                    f"for '{component_path}'."
                )
            raise cv.Invalid(error_msg, path=pin_path)


def _final_validate(config: ConfigType) -> None:
    """Final validation for Ethernet component."""
    _final_validate_wifi(config)
    _final_validate_spi(config)
    _final_validate_rmii_pins(config)


FINAL_VALIDATE_SCHEMA = _final_validate


_platform_filter = filter_source_files_from_platform(
    {
        "ethernet_component_esp32.cpp": {
            PlatformFramework.ESP32_IDF,
            PlatformFramework.ESP32_ARDUINO,
        },
        "ethernet_component_rp2.cpp": {PlatformFramework.RP2_ARDUINO},
        "esp_eth_phy_jl1101.c": {
            PlatformFramework.ESP32_IDF,
            PlatformFramework.ESP32_ARDUINO,
        },
        "w5500_custom_spi.cpp": {
            PlatformFramework.ESP32_IDF,
            PlatformFramework.ESP32_ARDUINO,
        },
    }
)


# The custom W5500 SPI driver is fully #ifdef'd on USE_ESP32 and
# USE_ETHERNET_W5500 (the platform filter map above handles non-ESP32).
_define_filter = filter_source_files_from_defines(
    {"w5500_custom_spi.cpp": "USE_ETHERNET_W5500"}
)


def _filter_source_files() -> list[str]:
    excluded = _platform_filter() + _define_filter()
    eth_data = CORE.data.get(DOMAIN, {})
    eth_type = eth_data.get(ETHERNET_TYPE_KEY)
    # Only compile the custom JL1101 driver when JL1101 is configured
    # and pioarduino doesn't have it builtin (it does before IDF 6.0)
    if eth_type != "JL1101":
        excluded.append("esp_eth_phy_jl1101.c")
    elif CORE.is_esp32 and not CORE.using_toolchain_esp_idf:
        from esphome.components.esp32 import idf_version

        # pioarduino has JL1101 builtin before IDF 6.0; exclude the custom driver
        # to avoid shadowing. Native IDF builds always need the custom driver.
        if idf_version() < cv.Version(6, 0, 0):
            excluded.append("esp_eth_phy_jl1101.c")
    # The platform and define filters can both name the same file
    return list(dict.fromkeys(excluded))


FILTER_SOURCE_FILES = _filter_source_files


ETHERNET_AUTOMATION_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(EthernetComponent),
    }
)

for _name, _check in (
    ("ethernet.connected", "is_connected()"),
    ("ethernet.enabled", "is_enabled()"),
):
    automation.register_apply_condition(_name, ETHERNET_AUTOMATION_SCHEMA, _check)

for _name, _call in (
    ("ethernet.enable", "enable()"),
    ("ethernet.disable", "disable()"),
):
    automation.register_apply_action(
        _name, ETHERNET_AUTOMATION_SCHEMA, automation.ApplyCall(_call)
    )

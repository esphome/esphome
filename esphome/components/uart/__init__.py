from collections.abc import Coroutine, Iterator
from dataclasses import dataclass, field
from enum import Enum
import itertools
from logging import getLogger
import math
import re
from typing import TYPE_CHECKING, Any

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components.const import CONF_DATA_BITS, CONF_PARITY, CONF_STOP_BITS
from esphome.components.esp32 import (
    VARIANT_ESP32,
    VARIANT_ESP32C2,
    VARIANT_ESP32C3,
    VARIANT_ESP32C5,
    VARIANT_ESP32C6,
    VARIANT_ESP32C61,
    VARIANT_ESP32H2,
    VARIANT_ESP32H4,
    VARIANT_ESP32H21,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
    variant_filtered_enum,
)
from esphome.config_helpers import (
    filter_source_files_from_defines,
    filter_source_files_from_platform,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_AFTER,
    CONF_BAUD_RATE,
    CONF_BYTES,
    CONF_DATA,
    CONF_DEBUG,
    CONF_DELIMITER,
    CONF_DIRECTION,
    CONF_DUMMY_RECEIVER,
    CONF_DUMMY_RECEIVER_ID,
    CONF_FLOW_CONTROL_PIN,
    CONF_HARDWARE_UART,
    CONF_ID,
    CONF_INVERTED,
    CONF_LAMBDA,
    CONF_MODE,
    CONF_NUMBER,
    CONF_OPEN_DRAIN,
    CONF_OTA,
    CONF_PLATFORM,
    CONF_PORT,
    CONF_PULLDOWN,
    CONF_PULLUP,
    CONF_RX_BUFFER_SIZE,
    CONF_RX_PIN,
    CONF_SEQUENCE,
    CONF_TIMEOUT,
    CONF_TRIGGER_ID,
    CONF_TX_BUFFER_SIZE,
    CONF_TX_PIN,
    CONF_UART_ID,
    PLATFORM_HOST,
    PlatformFramework,
)
from esphome.core import (
    CORE,
    ID,
    CoroPriority,
    core_data_accessor,
    coroutine_with_priority,
)
import esphome.final_validate as fv
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType
from esphome.yaml_util import make_data_base

if TYPE_CHECKING:
    from esphome.components.libretiny import HardwareUart

_LOGGER = getLogger(__name__)

CODEOWNERS = ["@esphome/core"]
DOMAIN = "uart"


uart_ns = cg.esphome_ns.namespace("uart")
UARTComponent = uart_ns.class_("UARTComponent")

IDFUARTComponent = uart_ns.class_("IDFUARTComponent", UARTComponent, cg.Component)
ESP8266UartComponent = uart_ns.class_(
    "ESP8266UartComponent", UARTComponent, cg.Component
)
RP2UartComponent = uart_ns.class_("RP2UartComponent", UARTComponent, cg.Component)
LibreTinyUARTComponent = uart_ns.class_(
    "LibreTinyUARTComponent", UARTComponent, cg.Component
)
HostUartComponent = uart_ns.class_("HostUartComponent", UARTComponent, cg.Component)
ZephyrUARTComponent = uart_ns.class_("ZephyrUARTComponent", UARTComponent, cg.Component)
# Base of UARTs without a wire (uart_virtual.h)
VirtualUARTComponent = uart_ns.class_("VirtualUARTComponent", UARTComponent)


NATIVE_UART_CLASSES = (
    str(IDFUARTComponent),
    str(ESP8266UartComponent),
    str(RP2UartComponent),
    str(LibreTinyUARTComponent),
    str(ZephyrUARTComponent),
)
# Native UARTs with a set_tx_break()
TX_BREAK_UART_CLASSES = (
    str(IDFUARTComponent),
    str(ESP8266UartComponent),
    str(RP2UartComponent),
    str(LibreTinyUARTComponent),
)

# Baud rates the nRF UARTE has a BAUDRATE register setting for
NRF52_BAUD_RATES = (
    1200,
    2400,
    4800,
    9600,
    14400,
    19200,
    28800,
    31250,
    38400,
    56000,
    57600,
    76800,
    115200,
    230400,
    250000,
    460800,
    921600,
    1000000,
)
# UARTE1 shares no registers with the console UART (UARTE0), SPIM2 or the TWIMs
NRF52_UART_NODE = "uart1"

HOST_BAUD_RATES = [
    50,
    75,
    110,
    134,
    150,
    200,
    300,
    600,
    1200,
    1800,
    2400,
    4800,
    9600,
    19200,
    38400,
    57600,
    115200,
    230400,
    460800,
    500000,
    576000,
    921600,
    1000000,
    1152000,
    1500000,
    2000000,
    2500000,
    3000000,
    3500000,
    4000000,
]

UARTDevice = uart_ns.class_("UARTDevice")
UARTDebugger = uart_ns.class_("UARTDebugger", automation.FiringComponent)
UARTDummyReceiver = uart_ns.class_("UARTDummyReceiver", cg.Component)
MULTI_CONF = True
MULTI_CONF_NO_DEFAULT = True


def is_host_uart(uart_id: ID, full_config: ConfigType) -> bool:
    return CORE.is_host and any(
        conf[CONF_ID] == uart_id for conf in full_config.get(DOMAIN) or []
    )


def validate_raw_data(value):
    if isinstance(value, str):
        return value.encode("utf-8")
    if isinstance(value, str):
        return value
    if isinstance(value, list):
        return cv.Schema([cv.hex_uint8_t])(value)
    raise cv.Invalid(
        "data must either be a string wrapped in quotes or a list of bytes"
    )


# Lengths are stored as uint16_t; reject longer payloads at validation.
validate_raw_payload = cv.All(validate_raw_data, cv.Length(max=65535))


def validate_rx_pin(value):
    value = pins.internal_gpio_input_pin_schema(value)
    if CORE.is_esp8266 and value[CONF_NUMBER] >= 16:
        raise cv.Invalid("Pins GPIO16 and GPIO17 cannot be used as RX pins on ESP8266.")
    return value


# (tx, rx) pin pairs that ESP8266UartComponent::setup() gives to a hardware UART; an unused pin matches any
ESP8266_SERIAL_PINS = ((1, 3), (15, 13))
ESP8266_SERIAL1_PINS = ((2, 8),)


def esp8266_hardware_uart_pins(
    tx_num: int | None, rx_num: int | None, pairs: tuple[tuple[int, int], ...]
) -> bool:
    return any(
        (tx_num is None or tx_num == tx) and (rx_num is None or rx_num == rx)
        for tx, rx in pairs
    )


CONF_AUTO_BAUD_SYNC_BYTE = "auto_baud_sync_byte"
# Matches SW_SERIAL_EDGE_MODE_MAX_BAUD; auto baud times edges, so it needs the edge decoder
ESP8266_EDGE_MODE_MAX_BAUD = 19200
# Runs up to 4 bits still decode at a 12% rate error
AUTO_BAUD_MAX_SYNC_RUN = 4


def validate_auto_baud(config: ConfigType) -> ConfigType:
    if (sync := config.get(CONF_AUTO_BAUD_SYNC_BYTE)) is None:
        return config
    tx_num = config[CONF_TX_PIN][CONF_NUMBER] if CONF_TX_PIN in config else None
    rx_num = config[CONF_RX_PIN][CONF_NUMBER]
    if esp8266_hardware_uart_pins(
        tx_num, rx_num, ESP8266_SERIAL_PINS + ESP8266_SERIAL1_PINS
    ):
        raise cv.Invalid(
            f"{CONF_AUTO_BAUD_SYNC_BYTE} needs software serial; these pins use a hardware UART",
            [CONF_AUTO_BAUD_SYNC_BYTE],
        )
    if config[CONF_BAUD_RATE] > ESP8266_EDGE_MODE_MAX_BAUD:
        raise cv.Invalid(
            f"{CONF_AUTO_BAUD_SYNC_BYTE} works up to {ESP8266_EDGE_MODE_MAX_BAUD} baud",
            [CONF_AUTO_BAUD_SYNC_BYTE],
        )
    data_bits = config[CONF_DATA_BITS]
    if sync >> data_bits:
        raise cv.Invalid(
            f"Sync byte 0x{sync:02X} does not fit in {data_bits} data bits",
            [CONF_AUTO_BAUD_SYNC_BYTE],
        )
    # The frame is timed from the start bit to its last edge, which must be at or after the last data bit
    frame = [0] + [(sync >> i) & 1 for i in range(data_bits)]
    if (parity := config[CONF_PARITY]) != "NONE":
        frame.append((sync.bit_count() + (parity == "ODD")) & 1)
    frame.append(1)  # stop bit
    last_edge = max(i for i in range(1, len(frame)) if frame[i] != frame[i - 1])
    if last_edge < data_bits:
        raise cv.Invalid(
            f"Sync byte 0x{sync:02X} ends in a long run of ones, too few edges to time; "
            "use a byte with alternating bits such as 0x55",
            [CONF_AUTO_BAUD_SYNC_BYTE],
        )
    # The sync byte itself is decoded at the nominal rate, so its runs must be short
    longest = max(len(list(run)) for _, run in itertools.groupby(frame))
    if longest > AUTO_BAUD_MAX_SYNC_RUN:
        raise cv.Invalid(
            f"Sync byte 0x{sync:02X} has a run of {longest} equal bits, too long to decode off the nominal rate; "
            "use a byte with alternating bits such as 0x55",
            [CONF_AUTO_BAUD_SYNC_BYTE],
        )
    return config


def _validate_auto_baud_sync_bytes(config: ConfigType) -> None:
    # The sync byte is a build-wide constant shared by every software UART
    if CONF_AUTO_BAUD_SYNC_BYTE not in config:
        return
    syncs = {
        conf[CONF_AUTO_BAUD_SYNC_BYTE]
        for conf in fv.full_config.get().get(DOMAIN, [])
        if CONF_AUTO_BAUD_SYNC_BYTE in conf
    }
    if len(syncs) > 1:
        raise cv.Invalid(
            f"All UARTs with {CONF_AUTO_BAUD_SYNC_BYTE} must use the same byte",
            [CONF_AUTO_BAUD_SYNC_BYTE],
        )


def validate_host_config(config):
    if CORE.is_host:
        if CONF_TX_PIN in config or CONF_RX_PIN in config:
            raise cv.Invalid(
                "TX and RX pins are not supported for UART on host platform."
            )
        if config[CONF_BAUD_RATE] not in HOST_BAUD_RATES:
            raise cv.Invalid(
                f"Host platform doesn't support baud rate {config[CONF_BAUD_RATE]}",
                path=[CONF_BAUD_RATE],
            )
    return config


def validate_rx_buffer_size(config):
    # Without an RX pin the buffer is not used
    if CORE.is_esp32 and CONF_RX_PIN in config:
        # ESP32 UART hardware FIFO is 128 bytes (LP UART is 16 bytes, but we use 128 as safe minimum)
        # rx_buffer_size must be greater than the hardware FIFO length
        min_buffer_size = 128
        if config[CONF_RX_BUFFER_SIZE] <= min_buffer_size:
            _LOGGER.warning(
                "UART rx_buffer_size (%d bytes) is too small and must be greater than the hardware "
                "FIFO size (%d bytes). The buffer size will be automatically adjusted at runtime.",
                config[CONF_RX_BUFFER_SIZE],
                min_buffer_size,
            )
    return config


def validate_nrf52_config(config: ConfigType) -> ConfigType:
    if not CORE.is_nrf52:
        return config
    from esphome.components.nrf52.const import VARIANT_NRF52840
    from esphome.components.nrf52.framework import get_nrf52_variant

    if get_nrf52_variant() != VARIANT_NRF52840:
        raise cv.Invalid("A hardware UART is supported only on the nRF52840")
    if config[CONF_BAUD_RATE] not in NRF52_BAUD_RATES:
        raise cv.Invalid(
            f"The nRF52 UART supports only these baud rates: {', '.join(map(str, NRF52_BAUD_RATES))}",
            path=[CONF_BAUD_RATE],
        )
    if config[CONF_DATA_BITS] != 8:
        raise cv.Invalid(
            "The nRF52 UART supports only 8 data bits", path=[CONF_DATA_BITS]
        )
    if config[CONF_PARITY] not in ("NONE", "EVEN"):
        raise cv.Invalid(
            "The nRF52 UART supports only NONE or EVEN parity", path=[CONF_PARITY]
        )
    if CONF_RX_PIN in config and config[CONF_RX_BUFFER_SIZE] == 0:
        raise cv.Invalid(
            "The nRF52 UART needs an rx_buffer_size above 0 to receive",
            path=[CONF_RX_BUFFER_SIZE],
        )
    for key in (CONF_TX_PIN, CONF_RX_PIN):
        if (pin := config.get(key)) is None:
            continue
        if pin.get(CONF_INVERTED):
            raise cv.Invalid("The nRF52 UART cannot invert a pin", path=[key])
        if pin[CONF_MODE].get(CONF_OPEN_DRAIN):
            raise cv.Invalid("The nRF52 UART cannot drive a pin open drain", path=[key])
    return config


def _uart_declare_type(value):
    if CORE.is_esp8266:
        return cv.declare_id(ESP8266UartComponent)(value)
    if CORE.is_esp32:
        return cv.declare_id(IDFUARTComponent)(value)
    if CORE.is_rp2:
        return cv.declare_id(RP2UartComponent)(value)
    if CORE.is_libretiny:
        return cv.declare_id(LibreTinyUARTComponent)(value)
    if CORE.is_host:
        return cv.declare_id(HostUartComponent)(value)
    if CORE.using_zephyr:
        return cv.declare_id(ZephyrUARTComponent)(value)
    raise NotImplementedError


UARTParityOptions = uart_ns.enum("UARTParityOptions")
UART_PARITY_OPTIONS = UARTParityOptions.options(
    "NONE", "EVEN", "ODD", prefix="UART_CONFIG_PARITY_"
)

CONF_FLUSH_TIMEOUT = "flush_timeout"
CONF_RX_FULL_THRESHOLD = "rx_full_threshold"
# The 128-byte hardware FIFO less the driver's headroom; the 16-byte LP UART clamps it at run time.
MAX_RX_FULL_THRESHOLD = 120
CONF_RX_TIMEOUT = "rx_timeout"
CONF_CLOCK_SOURCE = "clock_source"

UARTClockSource = cg.global_ns.enum("uart_sclk_t")
UART_CLOCK_SOURCES = UARTClockSource.options(
    "DEFAULT", "APB", "XTAL", "RTC", "REF_TICK", prefix="UART_SCLK_"
)

# Keep in sync with SOC_UART_SUPPORT_* in ESP-IDF's per-variant soc_caps.h.
UART_CLOCK_SOURCES_BY_VARIANT = {
    VARIANT_ESP32: ["DEFAULT", "APB", "REF_TICK"],
    VARIANT_ESP32C2: ["DEFAULT", "XTAL", "RTC"],
    VARIANT_ESP32C3: ["DEFAULT", "APB", "XTAL", "RTC"],
    VARIANT_ESP32C5: ["DEFAULT", "XTAL", "RTC"],
    VARIANT_ESP32C6: ["DEFAULT", "XTAL", "RTC"],
    VARIANT_ESP32C61: ["DEFAULT", "XTAL", "RTC"],
    VARIANT_ESP32H2: ["DEFAULT", "XTAL", "RTC"],
    VARIANT_ESP32H4: ["DEFAULT", "XTAL", "RTC"],
    VARIANT_ESP32H21: ["DEFAULT", "XTAL", "RTC"],
    VARIANT_ESP32P4: ["DEFAULT", "XTAL", "RTC"],
    VARIANT_ESP32S2: ["DEFAULT", "APB", "REF_TICK"],
    VARIANT_ESP32S3: ["DEFAULT", "APB", "XTAL", "RTC"],
    VARIANT_ESP32S31: ["DEFAULT", "XTAL", "RTC"],
}

UARTDirection = uart_ns.enum("UARTDirection")
UART_DIRECTIONS = UARTDirection.options("RX", "TX", "BOTH", prefix="UART_DIRECTION_")

# The reason for having CONF_BYTES at 150 by default:
#
# The log message buffer size is 512 bytes by default. About 35 bytes are
# used for the log prefix. That leaves us with 477 bytes for logging data.
# The default log output is hex, which uses 3 characters per represented
# byte (2 hex chars + 1 separator). That means that 477 / 3 = 159 bytes
# can be represented in a single log line. Using 150, because people love
# round numbers.
AFTER_DEFAULTS = {CONF_BYTES: 150, CONF_TIMEOUT: "100ms"}

CONF_DEBUG_PREFIX = "debug_prefix"

# By default, log in hex format when no specific sequence is provided.
DEFAULT_DEBUG_OUTPUT = "UARTDebug::log_hex(direction, bytes, ':', debug_prefix);"
DEFAULT_SEQUENCE = [{CONF_LAMBDA: make_data_base(DEFAULT_DEBUG_OUTPUT)}]


@schema_extractor("schema")
def maybe_empty_debug(value: ConfigType | None) -> ConfigType:
    # A bare `debug:` is valid; the schema dumper still walks DEBUG_SCHEMA
    if value is SCHEMA_EXTRACT:
        return DEBUG_SCHEMA
    if value is None:
        value = {}
    return DEBUG_SCHEMA(value)


def validate_port(value):
    value = cv.string(value)
    # Any depth, e.g. /dev/serial/by-id/...
    if not re.match(r"^/(?:[^/]+/)+[^/]+$", value):
        raise cv.Invalid("Port must be a valid device path")
    return value


DEBUG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(UARTDebugger),
        cv.Optional(CONF_DIRECTION, default="BOTH"): cv.enum(
            UART_DIRECTIONS, upper=True
        ),
        cv.Optional(CONF_AFTER, default=AFTER_DEFAULTS): cv.Schema(
            {
                cv.Optional(
                    CONF_BYTES, default=AFTER_DEFAULTS[CONF_BYTES]
                ): cv.validate_bytes,
                cv.Optional(
                    CONF_TIMEOUT, default=AFTER_DEFAULTS[CONF_TIMEOUT]
                ): cv.positive_time_period_milliseconds,
                cv.Optional(CONF_DELIMITER): cv.All(
                    validate_raw_data, cv.Length(max=255)
                ),
            }
        ),
        cv.Optional(
            CONF_SEQUENCE, default=DEFAULT_SEQUENCE
        ): automation.validate_automation(single=True),
        cv.Optional(CONF_DUMMY_RECEIVER, default=False): cv.boolean,
        cv.GenerateID(CONF_DUMMY_RECEIVER_ID): cv.declare_id(UARTDummyReceiver),
        cv.Optional(CONF_DEBUG_PREFIX, default=""): cv.string,
    }
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): _uart_declare_type,
            cv.Required(CONF_BAUD_RATE): cv.int_range(min=1),
            cv.Optional(CONF_TX_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_RX_PIN): validate_rx_pin,
            cv.Optional(CONF_FLOW_CONTROL_PIN): cv.All(
                cv.only_on_esp32, pins.internal_gpio_output_pin_schema
            ),
            cv.Optional(CONF_PORT): cv.All(validate_port, cv.only_on(PLATFORM_HOST)),
            cv.Optional(CONF_RX_BUFFER_SIZE, default=256): cv.validate_bytes,
            cv.Optional(CONF_TX_BUFFER_SIZE): cv.All(
                cv.only_on_esp32, cv.validate_bytes, cv.int_range(min=129)
            ),
            cv.Optional(CONF_RX_FULL_THRESHOLD): cv.All(
                cv.only_on_esp32,
                cv.validate_bytes,
                cv.int_range(min=1, max=MAX_RX_FULL_THRESHOLD),
            ),
            cv.SplitDefault(CONF_RX_TIMEOUT, esp32=2): cv.All(
                cv.only_on_esp32, cv.validate_bytes, cv.int_range(min=0, max=92)
            ),
            cv.Optional(CONF_FLUSH_TIMEOUT): cv.All(
                cv.only_on_esp32, cv.positive_time_period_milliseconds
            ),
            cv.Optional(CONF_CLOCK_SOURCE): cv.All(
                cv.only_on_esp32,
                variant_filtered_enum(UART_CLOCK_SOURCES_BY_VARIANT, upper=True),
            ),
            cv.Optional(CONF_STOP_BITS, default=1): cv.one_of(1, 2, int=True),
            cv.Optional(CONF_DATA_BITS, default=8): cv.int_range(min=5, max=8),
            cv.Optional(CONF_PARITY, default="NONE"): cv.enum(
                UART_PARITY_OPTIONS, upper=True
            ),
            cv.Optional(CONF_DEBUG): maybe_empty_debug,
            cv.Optional(CONF_AUTO_BAUD_SYNC_BYTE): cv.All(
                cv.only_on_esp8266, cv.hex_uint8_t
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.has_at_least_one_key(CONF_TX_PIN, CONF_RX_PIN, CONF_PORT),
    validate_host_config,
    cv.key_requires(CONF_AUTO_BAUD_SYNC_BYTE, CONF_RX_PIN),
    validate_auto_baud,
    validate_rx_buffer_size,
    validate_nrf52_config,
)


def _libretiny_hardware_uart(config: ConfigType) -> "HardwareUart | None":
    """Hardware UART the board can route the configured pins to; None if none can or the board is unknown."""
    from esphome.components.libretiny import get_hardware_uarts, has_software_serial

    # Pin flags make setup() use SoftwareSerial where the family has it
    if has_software_serial() and any(
        pin[CONF_MODE].get(flag)
        for pin in (config.get(CONF_TX_PIN), config.get(CONF_RX_PIN))
        if pin is not None
        for flag in (CONF_OPEN_DRAIN, CONF_PULLUP, CONF_PULLDOWN)
    ):
        return None
    tx, rx = _pin_numbers(config)
    return next(
        (
            uart
            for uart in get_hardware_uarts()
            if tx in (None, *uart.tx_pins) and rx in (None, *uart.rx_pins)
        ),
        None,
    )


def libretiny_uses_software_serial(config: ConfigType) -> bool:
    """True when setup() opens this bus with SoftwareSerial; False for a board without pin data."""
    from esphome.components.libretiny import get_hardware_uarts, has_software_serial

    return (
        has_software_serial()
        and bool(get_hardware_uarts())
        and _libretiny_hardware_uart(config) is None
    )


def _pin_numbers(config: ConfigType) -> tuple[int | None, ...]:
    """The tx and rx pin numbers of this bus, None for one it does not have."""
    return tuple(
        config[pin][CONF_NUMBER] if pin in config else None
        for pin in (CONF_TX_PIN, CONF_RX_PIN)
    )


# The pins of the hardware UART that a logger with this hardware_uart writes to
_ESP8266_LOGGER_PINS = {
    "UART0": ESP8266_SERIAL_PINS[:1],
    "UART0_SWAP": ESP8266_SERIAL_PINS[1:],
    "UART1": ESP8266_SERIAL1_PINS,
}


def esp8266_uses_software_serial(config: ConfigType) -> bool:
    """True when the pins, or the port of the logger, make setup() open this bus with SoftwareSerial.

    For final validation. A second bus on UART0 pins falls back to it at boot too; this returns False for that bus.
    """
    from esphome.components.logger import serial_hardware_uart

    # A logger on UART0 keeps it to its own pin pair
    selection = serial_hardware_uart()
    uart0 = (
        _ESP8266_LOGGER_PINS[selection]
        if selection in ("UART0", "UART0_SWAP")
        else ESP8266_SERIAL_PINS
    )
    return not esp8266_hardware_uart_pins(
        *_pin_numbers(config), uart0 + ESP8266_SERIAL1_PINS
    )


def _libretiny_logger_port(selection: str) -> int | None:
    """Hardware UART a logger with this hardware_uart writes to; None when the board data does not tell."""
    from esphome.components.libretiny import get_default_uart_port, get_hardware_uarts

    ports = {uart.port for uart in get_hardware_uarts()}
    # a port the board does not have falls back to the default port
    if selection.startswith("UART") and (port := int(selection[-1])) in ports:
        return port
    return get_default_uart_port()


def esp8266_logger_shares_port(config: ConfigType) -> bool:
    """Whether the logger writes to the hardware UART that ESP8266UartComponent::setup() picks for this bus."""
    from esphome.components.logger import serial_hardware_uart

    if (selection := serial_hardware_uart()) is None:
        return False
    # setup() skips the UART0 pins that the logger does not use, so only the logger's own pins share
    return esp8266_hardware_uart_pins(
        *_pin_numbers(config), _ESP8266_LOGGER_PINS.get(selection, ())
    )


def libretiny_logger_shares_port(config: ConfigType) -> bool | None:
    """Whether the logger writes to the hardware UART of this bus; None when it cannot be told."""
    from esphome.components.libretiny import get_hardware_uarts
    from esphome.components.logger import serial_hardware_uart

    if (selection := serial_hardware_uart()) is None:
        return False
    # without pin data the port of the bus is matched at boot
    if not get_hardware_uarts():
        return None
    if (uart := _libretiny_hardware_uart(config)) is None:
        return False
    if (port := _libretiny_logger_port(selection)) is None:
        return None
    return uart.port == port


def _final_validate(config: ConfigType) -> None:
    _validate_auto_baud_sync_bytes(config)
    if CORE.is_libretiny:
        _validate_libretiny_pins(config)
    if CORE.is_nrf52:
        others = [
            other
            for other in fv.full_config.get().get(DOMAIN, [])
            if other[CONF_ID] != config[CONF_ID]
            and (CONF_TX_PIN in other or CONF_RX_PIN in other)
        ]
        if others:
            raise cv.Invalid(
                f"Only one hardware UART is supported on the nRF52; {others[0][CONF_ID]} already uses it"
            )
        if CONF_TX_PIN in config or CONF_RX_PIN in config:
            _validate_nrf52_uart_free(fv.full_config.get())


def _validate_nrf52_uart_free(full_config: ConfigType) -> None:
    """Refuse other users of the UARTE that the hardware UART takes."""
    from esphome.components.nrf52.const import CONF_TRANSPORT

    for ota in full_config.get(CONF_OTA, []):
        if (
            ota.get(CONF_PLATFORM) == "zephyr_mcumgr"
            and ota.get(CONF_TRANSPORT, {}).get(CONF_HARDWARE_UART) == "UART1"
        ):
            raise cv.Invalid(
                "The nRF52 hardware UART uses UART1, which zephyr_mcumgr OTA also uses for its transport; "
                "set the OTA transport's hardware_uart to another port"
            )


def _add_nrf52_uart_overlay(config: ConfigType) -> None:
    """Route UARTE1 to the configured pins."""
    from esphome.components.zephyr import zephyr_add_overlay, zephyr_add_prj_conf

    zephyr_add_prj_conf("SERIAL", True)
    zephyr_add_prj_conf("UART_INTERRUPT_DRIVEN", True)
    zephyr_add_prj_conf("RING_BUFFER", True)
    # Nordic SoCs default this off; setup() and load_settings() call uart_configure()
    zephyr_add_prj_conf("UART_USE_RUNTIME_CONFIGURE", True)
    groups = []
    for signal, key in (("UART_TX", CONF_TX_PIN), ("UART_RX", CONF_RX_PIN)):
        if (pin := config.get(key)) is None:
            continue
        number = pin[CONF_NUMBER]
        bias = ""
        if pin[CONF_MODE].get(CONF_PULLUP):
            bias = "bias-pull-up;"
        elif pin[CONF_MODE].get(CONF_PULLDOWN):
            bias = "bias-pull-down;"
        groups.append((f"<NRF_PSEL({signal}, {number // 32}, {number % 32})>", bias))

    def group_block(low_power: bool) -> str:
        return "".join(
            f"group{index} {{ psels = {psel}; {bias}{' low-power-enable;' if low_power else ''} }};"
            for index, (psel, bias) in enumerate(groups, start=1)
        )

    node = NRF52_UART_NODE
    zephyr_add_overlay(
        f"""
            &pinctrl {{
                {node}_esphome_default: {node}_esphome_default {{ {group_block(False)} }};
                {node}_esphome_sleep: {node}_esphome_sleep {{ {group_block(True)} }};
            }};
            &{node} {{
                compatible = "nordic,nrf-uarte";
                status = "okay";
                current-speed = <{config[CONF_BAUD_RATE]}>;
                pinctrl-0 = <&{node}_esphome_default>;
                pinctrl-1 = <&{node}_esphome_sleep>;
                pinctrl-names = "default", "sleep";
            }};
        """
    )


def _validate_libretiny_pins(config: ConfigType) -> None:
    from esphome.components.libretiny import (
        can_choose_uart_pins,
        get_hardware_uarts,
        get_libretiny_board,
        has_software_serial,
    )

    # A board without pin data is matched against its default pins at boot
    if not (uarts := get_hardware_uarts()):
        return
    board = get_libretiny_board()
    uart = _libretiny_hardware_uart(config)
    if uart is None:
        if has_software_serial():
            return
        choices = "; ".join(
            f"UART{u.port}: TX={'/'.join(map(str, u.tx_pins)) or 'none'}, "
            f"RX={'/'.join(map(str, u.rx_pins)) or 'none'}"
            for u in uarts
        )
        raise cv.Invalid(
            f"Board {board} has no hardware UART on these pins. Pin numbers per UART: {choices}"
        )
    # Two entries on one port would share the Serial object, and the second begin() would move its pins
    for other in fv.full_config.get().get(DOMAIN, []):
        if other is config or other[CONF_ID] == config[CONF_ID]:
            continue
        if (
            other_uart := _libretiny_hardware_uart(other)
        ) and other_uart.port == uart.port:
            raise cv.Invalid(
                f"UART {other[CONF_ID]} already uses hardware UART{uart.port} of board {board}"
            )
    if not uart.pin_choices:
        return
    # A left-out direction with no default pin is opened on an invalid pin, which hangs at boot
    for key, role, choices in (
        (CONF_TX_PIN, "TX", uart.tx_pin_choices),
        (CONF_RX_PIN, "RX", uart.rx_pin_choices),
    ):
        if choices and key not in config:
            raise cv.Invalid(
                f"UART{uart.port} of board {board} has no default {role} pin, so it needs {key}"
            )
    if not can_choose_uart_pins():
        raise cv.Invalid(
            f"Choosing the pins of UART{uart.port} on board {board} needs LibreTiny 1.12.0 or later"
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def debug_to_code(config: ConfigType, parent: cg.MockObj) -> None:
    # The debugger is named by the debug block's trigger_id
    sequence = {**config[CONF_SEQUENCE], CONF_TRIGGER_ID: config[CONF_TRIGGER_ID]}
    # A sequence that defers (delay, ble_client actions) keeps its arguments, so only it needs its own copy
    bytes_type = cg.std_vector.template(cg.uint8)
    if not automation.has_non_synchronous_actions(config[CONF_SEQUENCE]):
        bytes_type = bytes_type.operator("ref").operator("const")
    debugger = await automation.build_component_automation(
        sequence,
        automation.FireCallback,
        template_args=[UARTDebugger],
        args=[
            (UARTDirection, "direction"),
            (bytes_type, "bytes"),
            (cg.StringRef, "debug_prefix"),
        ],
        ctor_args=[parent],
    )
    cg.add(debugger.set_direction(config[CONF_DIRECTION]))
    after = config[CONF_AFTER]
    cg.add(debugger.set_after_bytes(after[CONF_BYTES]))
    cg.add(debugger.set_after_timeout(after[CONF_TIMEOUT]))
    if delimiter := after.get(CONF_DELIMITER):
        table = cg.shared_progmem_array(
            "uart_debug_delimiter", cg.uint8, [int(b) for b in delimiter]
        )
        cg.add(debugger.set_after_delimiter(table, len(delimiter)))
    if config[CONF_DUMMY_RECEIVER]:
        dummy = cg.new_Pvariable(config[CONF_DUMMY_RECEIVER_ID], parent)
        await cg.register_component(dummy, {})
    if debug_prefix := config[CONF_DEBUG_PREFIX]:
        cg.add(debugger.set_debug_prefix(debug_prefix))
    cg.add_define("USE_UART_DEBUGGER")


async def to_code(config):
    cg.add_global(uart_ns.using)
    # A hardware UART is configured; uart can also be loaded only for virtual UARTs
    cg.add_define("USE_UART_HARDWARE")
    var = await cg.new_component(config)

    cg.add(var.set_baud_rate(config[CONF_BAUD_RATE]))

    await cg.add_pin(var.set_tx_pin, config.get(CONF_TX_PIN))
    await cg.add_pin(var.set_rx_pin, config.get(CONF_RX_PIN))
    await cg.add_pin(var.set_flow_control_pin, config.get(CONF_FLOW_CONTROL_PIN))
    cg.add_optional(var.set_name, config.get(CONF_PORT))
    cg.add(var.set_rx_buffer_size(config[CONF_RX_BUFFER_SIZE]))
    if CORE.is_esp32:
        if CONF_RX_FULL_THRESHOLD not in config:
            # A threshold requested with request_rx_full_threshold(), else one of about 10ms. Without the RX timeout
            # a short frame leaves the FIFO only at the threshold, so a request is not used then.
            bytelength = config[CONF_DATA_BITS] + config[CONF_STOP_BITS] + 1
            if config[CONF_PARITY] != "NONE":
                bytelength += 1
            threshold = max(
                1,
                min(
                    MAX_RX_FULL_THRESHOLD,
                    math.floor((config[CONF_BAUD_RATE] / (bytelength * 1000 / 10)) - 1),
                ),
            )
            if config[CONF_RX_TIMEOUT] != 0:
                threshold = _get_data().rx_full_thresholds.get(
                    str(config[CONF_ID]), threshold
                )
            config[CONF_RX_FULL_THRESHOLD] = threshold
        cg.add(var.set_rx_full_threshold(config[CONF_RX_FULL_THRESHOLD]))
        cg.add(var.set_rx_timeout(config[CONF_RX_TIMEOUT]))
        cg.add_optional(var.set_flush_timeout, config.get(CONF_FLUSH_TIMEOUT))
        cg.add_optional(var.set_tx_buffer_size, config.get(CONF_TX_BUFFER_SIZE))
        # The member already defaults to UART_SCLK_DEFAULT, so only emit a real choice
        if (clock_source := config.get(CONF_CLOCK_SOURCE, "DEFAULT")) != "DEFAULT":
            cg.add(var.set_clock_source(UART_CLOCK_SOURCES[clock_source]))
    cg.add(var.set_stop_bits(config[CONF_STOP_BITS]))
    cg.add(var.set_data_bits(config[CONF_DATA_BITS]))
    # Skip the setter when the config matches the C++ initializer (UART_CONFIG_PARITY_NONE).
    if (parity := config[CONF_PARITY]) != "NONE":
        cg.add(var.set_parity(parity))

    if CONF_DEBUG in config:
        await debug_to_code(config[CONF_DEBUG], var)

    if (sync := config.get(CONF_AUTO_BAUD_SYNC_BYTE)) is not None:
        cg.add_define("USE_UART_AUTO_BAUD")
        cg.add_define("UART_AUTO_BAUD_SYNC_BYTE", sync)

    # ESP8266: Enable the Arduino Serial objects that setup() may pick for these pins
    if CORE.is_esp8266:
        from esphome.components.esp8266.const import enable_serial, enable_serial1
        from esphome.components.esp8266.gpio import request_pin_initial_level

        if (tx_pin := config.get(CONF_TX_PIN)) is not None:
            # TX idles high; the default start level, off, is a break that lasts until setup()
            request_pin_initial_level(tx_pin, True)

        tx_num = config[CONF_TX_PIN][CONF_NUMBER] if CONF_TX_PIN in config else None
        rx_num = config[CONF_RX_PIN][CONF_NUMBER] if CONF_RX_PIN in config else None

        # Check if this config could use Serial (UART0 regular or swap)
        if esp8266_hardware_uart_pins(tx_num, rx_num, ESP8266_SERIAL_PINS):
            enable_serial()
            cg.add_define("USE_ESP8266_UART_SERIAL")
        # Check if this config could use Serial1
        if esp8266_hardware_uart_pins(tx_num, rx_num, ESP8266_SERIAL1_PINS):
            enable_serial1()
            cg.add_define("USE_ESP8266_UART_SERIAL1")

    if CORE.is_nrf52:
        _add_nrf52_uart_overlay(config)
        cg.add(
            var.set_device(
                cg.RawExpression(f"DEVICE_DT_GET(DT_NODELABEL({NRF52_UART_NODE}))")
            )
        )

    if CORE.is_libretiny and (uart := _libretiny_hardware_uart(config)) is not None:
        cg.add(var.set_hardware_port(uart.port))
        if uart.pin_choices:
            cg.add_define("USE_UART_LIBRETINY_PIN_ROUTING")

    CORE.add_job(final_step)


# A schema to use for all UART devices, all UART integrations must extend this!
UART_DEVICE_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_UART_ID): cv.use_id(UARTComponent),
    }
)

KEY_UART_DEVICES = "uart_devices"
KEY_UART_EXCLUSIVE = "uart_exclusive"


@dataclass
class UARTData:
    # (UART, the UART whose settings it runs with), in the order they were declared.
    settings_sources: list[tuple[ID, ID]] = field(default_factory=list)
    # UARTs that drop what is written to them.
    receive_only: list[ID] = field(default_factory=list)
    # UARTs whose received bytes do not keep the timing of a serial line.
    unclocked: list[ID] = field(default_factory=list)
    # Unclocked UARTs that still send their bytes on a serial line at their baud rate, e.g. a USB serial adapter.
    serial_adapters: list[ID] = field(default_factory=list)
    # UARTs that serve several clients at once, e.g. a tcp_uart server with max_connections above 1.
    multi_client: list[ID] = field(default_factory=list)
    # UARTs that inherit settings but send each reply to the client that asked, e.g. a protocol gateway.
    reply_routers: list[ID] = field(default_factory=list)
    # RX full thresholds that replace the default of a UART whose config sets none, by UART name.
    rx_full_thresholds: dict[str, int] = field(default_factory=dict)


_get_data = core_data_accessor(DOMAIN, UARTData)


def inherit_settings(
    uart_id: ID, source_id: ID, *, routes_replies: bool = False
) -> None:
    """Check the devices on a UART against the baud rate, data bits, parity and stop bits of another one.

    For a UART without settings of its own that passes on the bytes of source_id. Call it from
    CONFIG_SCHEMA: the devices' final validation can run before that of the caller. Such a UART serves the
    clients of source_id, unless routes_replies: it sends each reply to the client that asked by itself.
    """
    data = _get_data()
    data.settings_sources.append((uart_id, source_id))
    if routes_replies:
        data.reply_routers.append(uart_id)


def _settings_chain(uart_id: ID) -> Iterator[ID]:
    """Yield uart_id, then each UART it inherits settings from in turn."""
    sources = {str(uart): source for uart, source in _get_data().settings_sources}
    yield uart_id
    # pop() ends the walk on a loop.
    while (uart_id := sources.pop(str(uart_id), None)) is not None:
        yield uart_id


def mark_receive_only(uart_id: ID) -> None:
    """Reject devices that require TX on uart_id, a UART that drops what is written to it.

    Call it from CONFIG_SCHEMA, like inherit_settings().
    """
    _get_data().receive_only.append(uart_id)


def _receive_only_uart(uart_id: ID) -> str | None:
    """Return the name of the receive-only UART that a write to uart_id ends in, or None."""
    data = _get_data()
    sources = {str(uart): source for uart, source in data.settings_sources}
    # By name: a generated id is named only after the schemas ran.
    receive_only = {str(uart) for uart in data.receive_only}
    seen = set()
    # A repeated name ends the walk on a loop.
    while (name := str(uart_id)) not in seen:
        if name in receive_only:
            return name
        seen.add(name)
        if (uart_id := sources.get(name)) is None:
            return None
    return None


def _settings_source(uart_id: ID) -> ID | None:
    """Return the UART whose settings uart_id runs with, following every hop, or None."""
    chain = list(_settings_chain(uart_id))
    return chain[-1] if len(chain) > 1 else None


def apply_inherited_settings(var: cg.MockObj, uart_id: ID) -> None:
    """Give var the baud rate, data bits, parity and stop bits of the UART that inherit_settings() named for uart_id.

    inherit_settings() must have been called for uart_id first.
    """
    if (source_id := _settings_source(uart_id)) is None:
        raise ValueError(f"inherit_settings() was not called for UART '{uart_id}'")
    source = CORE.config.get_config_for_path(
        CORE.config.get_path_for_id(source_id)[:-1]
    )
    cg.add(var.set_baud_rate(source[CONF_BAUD_RATE]))
    cg.add(var.set_data_bits(source[CONF_DATA_BITS]))
    cg.add(var.set_stop_bits(source[CONF_STOP_BITS]))
    cg.add(var.set_parity(source[CONF_PARITY]))


def wire_time_ms(uart_id: ID, byte_count: int) -> float | None:
    """Time byte_count bytes take on the line of uart_id, or of the UART it inherits settings from.

    None for a UART without a baud rate. For to_code, where CORE.config holds every UART.
    """
    source_id = _settings_source(uart_id) or uart_id
    config = CORE.config.get_config_for_path(
        CORE.config.get_path_for_id(source_id)[:-1]
    )
    if not (baud_rate := config.get(CONF_BAUD_RATE)):
        return None
    # Start bit, data bits, parity bit and stop bits
    bits = 1 + config.get(CONF_DATA_BITS, 8) + float(config.get(CONF_STOP_BITS, 1))
    if config.get(CONF_PARITY, "NONE") != "NONE":
        bits += 1
    return byte_count * bits * 1000 / baud_rate


def mark_unclocked(uart_id: ID) -> ID:
    """Record that the bytes of uart_id do not arrive with the timing of a serial line, e.g. over TCP or USB.

    A gap between them says nothing about where a frame ends. Use it on the UART's declared id,
    cv.All(cv.declare_id(MyUart), uart.mark_unclocked), so that every to_code sees it.
    """
    _get_data().unclocked.append(uart_id)
    return uart_id


def _is_listed(uart_id: ID, uarts: list[ID]) -> bool:
    # By name: a generated id is named only after the schemas ran.
    return any(str(uart) == str(uart_id) for uart in uarts)


def is_unclocked(uart_id: ID) -> bool:
    """Return True if uart_id was passed to mark_unclocked()."""
    return _is_listed(uart_id, _get_data().unclocked)


def mark_serial_adapter(uart_id: ID) -> ID:
    """Like mark_unclocked(), for an adapter that still sends the bytes on a serial line at its baud rate (USB serial)."""
    _get_data().serial_adapters.append(uart_id)
    return mark_unclocked(uart_id)


def line_time_ms(uart_id: ID, byte_count: int) -> float | None:
    """wire_time_ms() for a UART whose bytes cross a serial line; None for an unclocked one without a line (TCP, BLE, virtual).

    A UART that is not marked itself is judged by the nearest marked UART it inherits settings from.
    """
    marked = next((hop for hop in _settings_chain(uart_id) if is_unclocked(hop)), None)
    if marked is not None and not _is_listed(marked, _get_data().serial_adapters):
        return None
    return wire_time_ms(uart_id, byte_count)


def mark_multi_client(uart_id: ID) -> None:
    """Record that uart_id serves several clients at once, so a reply cannot be tied to the client that asked."""
    _get_data().multi_client.append(uart_id)


def request_rx_full_threshold(uart_id: ID, threshold: int) -> None:
    """Use threshold as the RX full threshold of uart_id when its config sets none.

    Only ESP32 hardware UARTs have the option; on other UARTs, and on one with rx_timeout: 0, where a
    short frame would wait in the FIFO for the threshold, the request does nothing. Call it
    before code generation, e.g. from FINAL_VALIDATE_SCHEMA. The highest request wins.
    """
    thresholds = _get_data().rx_full_thresholds
    thresholds[str(uart_id)] = max(threshold, thresholds.get(str(uart_id), 0))


def is_multi_client(uart_id: ID) -> bool:
    """Return True if uart_id, or a UART whose bytes it passes on, was passed to mark_multi_client().

    The walk stops at a UART that routes its replies (inherit_settings(routes_replies=True)). Marks are
    recorded while the marking component's CONFIG_SCHEMA is validated, so call this from
    FINAL_VALIDATE_SCHEMA, where every mark is in place.
    """
    data = _get_data()
    marked = {str(uart) for uart in data.multi_client}
    routers = {str(uart) for uart in data.reply_routers}
    for hop in _settings_chain(uart_id):
        if str(hop) in marked:
            return True
        if str(hop) in routers:
            return False
    return False


@dataclass(frozen=True)
class HardwareUARTSettings:
    """Settings of a UART declared under uart:, as hardware_uart_settings() returns them."""

    rx_buffer_size: int
    has_tx_pin: bool
    has_debug: bool


def hardware_uart_settings(uart_id: ID) -> HardwareUARTSettings | None:
    """Return the settings of the UART declared under uart: as uart_id, for final validation.

    None when uart_id is declared elsewhere, such as a USB UART channel.
    """
    for conf in fv.full_config.get().get(DOMAIN) or []:
        if conf[CONF_ID] == uart_id:
            return HardwareUARTSettings(
                rx_buffer_size=conf[CONF_RX_BUFFER_SIZE],
                has_tx_pin=CONF_TX_PIN in conf,
                has_debug=CONF_DEBUG in conf,
            )
    return None


class Framing(Enum):
    """Data bits, parity and stop bits of a UART, for final_validate_device_schema(framing=...)."""

    F_8N1 = (8, "NONE", 1)
    F_8E1 = (8, "EVEN", 1)
    F_8N2 = (8, "NONE", 2)
    F_7E1 = (7, "EVEN", 1)


def final_validate_device_schema(
    name: str,
    *,
    uart_bus: str = CONF_UART_ID,
    baud_rate: int | None = None,
    require_tx: bool = False,
    require_rx: bool = False,
    framing: Framing | None = None,
    data_bits: int | None = None,
    parity: str | None = None,
    stop_bits: int | None = None,
):
    if framing is not None:
        if (data_bits, parity, stop_bits) != (None, None, None):
            raise ValueError(
                "framing cannot be combined with data_bits, parity or stop_bits"
            )
        data_bits, parity, stop_bits = framing.value

    def validate_baud_rate(value):
        if value != baud_rate:
            raise cv.Invalid(
                f"Component {name} requires baud rate {baud_rate} for the uart referenced by {uart_bus}"
            )
        return value

    def validate_pin(opt, device):
        def validator(value):
            if opt in device and not CORE.testing_mode:
                raise cv.Invalid(
                    f"The uart {opt} is used both by {name} and {device[opt]}, "
                    f"but can only be used by one. Please create a new uart bus for {name}."
                )
            device[opt] = name
            return value

        return validator

    def validate_data_bits(value):
        if value != data_bits:
            raise cv.Invalid(
                f"Component {name} requires {data_bits} data bits for the uart referenced by {uart_bus}"
            )
        return value

    def validate_parity(value):
        if value != parity:
            raise cv.Invalid(
                f"Component {name} requires parity {parity} for the uart referenced by {uart_bus}"
            )
        return value

    def validate_stop_bits(value):
        # usb_uart channels store stop bits as strings ("1", "1.5", "2").
        if float(value) != stop_bits:
            raise cv.Invalid(
                f"Component {name} requires {stop_bits} stop bits for the uart referenced by {uart_bus}"
            )
        return value

    def validate_hub(hub_config):
        hub_schema = {}
        settings_schema = {}
        uart_id = hub_config[CONF_ID]
        uart_id_type_str = str(uart_id.type)
        devices = fv.full_config.get().data.setdefault(KEY_UART_DEVICES, {})
        device = devices.setdefault(uart_id, {})

        if require_tx and (receive_only_name := _receive_only_uart(uart_id)):
            # A chain ends in another UART than the one that is named, so name that one.
            ends_in = (
                "it is receive-only"
                if receive_only_name == str(uart_id)
                else f"its writes end in the receive-only {receive_only_name}"
            )
            raise cv.Invalid(
                f"Component {name} requires the uart referenced by {uart_bus} to transmit, but {ends_in}"
            )
        if require_tx and uart_id_type_str in NATIVE_UART_CLASSES:
            hub_schema[
                cv.Required(
                    CONF_TX_PIN,
                    msg=f"Component {name} requires uart referenced by {uart_bus} to declare a tx_pin",
                )
            ] = validate_pin(CONF_TX_PIN, device)
        if require_rx and uart_id_type_str in NATIVE_UART_CLASSES:
            hub_schema[
                cv.Required(
                    CONF_RX_PIN,
                    msg=f"Component {name} requires uart referenced by {uart_bus} to declare a rx_pin",
                )
            ] = validate_pin(CONF_RX_PIN, device)
        if baud_rate is not None:
            settings_schema[cv.Required(CONF_BAUD_RATE)] = validate_baud_rate
        if data_bits is not None:
            settings_schema[cv.Required(CONF_DATA_BITS)] = validate_data_bits
        if parity is not None:
            settings_schema[cv.Required(CONF_PARITY)] = validate_parity
        if stop_bits is not None:
            settings_schema[cv.Required(CONF_STOP_BITS)] = validate_stop_bits
        if (source_id := _settings_source(uart_id)) is None:
            hub_schema.update(settings_schema)
        elif settings_schema:
            try:
                fv.id_declaration_match_schema(settings_schema)(source_id)
            except cv.MultipleInvalid as err:
                # Each error keeps its path at the source UART; a missing key keeps ESPHome's wording.
                raise cv.MultipleInvalid(
                    [
                        e
                        if isinstance(e, cv.RequiredFieldInvalid)
                        else cv.Invalid(f"{e.msg} (via {uart_id})", e.path)
                        for e in err.errors
                    ]
                ) from err
        return cv.Schema(hub_schema, extra=cv.ALLOW_EXTRA)(hub_config)

    return cv.Schema(
        {cv.Required(uart_bus): fv.id_declaration_match_schema(validate_hub)},
        extra=cv.ALLOW_EXTRA,
    )


def subtree_references_uart(node: object, uart_id: str, *conf_keys: str) -> bool:
    """Return True if any dict in the subtree has a conf_keys entry (uart_id by default) naming this bus.

    For the final validation of a component that needs a UART for itself. Bare
    `id:` references (a uart.write action) and lambdas are not found.
    """
    conf_keys = conf_keys or (CONF_UART_ID,)
    if isinstance(node, dict):
        return any(
            # the value is one id, or a list of ids
            (
                key in conf_keys
                and uart_id in map(str, value if isinstance(value, list) else [value])
            )
            or subtree_references_uart(value, uart_id, *conf_keys)
            for key, value in node.items()
        )
    if isinstance(node, list):
        return any(subtree_references_uart(item, uart_id, *conf_keys) for item in node)
    return False


def claim_exclusive(
    config: ConfigType,
    owner: str,
    conf_key: str = CONF_UART_ID,
    scan_keys: tuple[str, ...] | None = None,
) -> None:
    """Claim the UART in config[conf_key] for owner alone; call it from final validation.

    Fails on a second owner entry for that UART, on a UART another owner claimed, on
    another domain that names it by one of scan_keys (uart_id and conf_key by default)
    and on a dummy_receiver in its debug. The checks against other owners and domains
    are skipped in testing mode. owner must be the caller's top-level config key: the
    scan skips that domain.
    """
    full_config = fv.full_config.get()
    uart_id = str(config[conf_key])
    claims = full_config.data.setdefault(KEY_UART_EXCLUSIVE, {})
    # Per owner, not per key: one UART named under two of the owner's keys is two readers
    used = claims.setdefault(owner, set())
    if uart_id in used:
        raise cv.Invalid(
            f"The UART '{uart_id}' is already used by another '{owner}' entry. "
            f"Each {owner} needs its own UART.",
            [conf_key],
        )
    used.add(uart_id)
    if scan_keys is None:
        scan_keys = (CONF_UART_ID, conf_key)
    # Grouped CI builds share buses, like final_validate_device_schema()'s pin check.
    if not CORE.testing_mode:
        # A claim under a key the scan does not look for, such as a bridge's peer_id
        for other, other_uarts in claims.items():
            if other != owner and uart_id in other_uarts:
                raise cv.Invalid(
                    f"The UART '{uart_id}' is also used by '{other}'. "
                    f"{owner} requires exclusive use of that UART.",
                    [conf_key],
                )
        # An empty scan_keys skips the scan: subtree_references_uart() would fall back to uart_id.
        if scan_keys:
            for domain, domain_conf in full_config.items():
                if domain != owner and subtree_references_uart(
                    domain_conf, uart_id, *scan_keys
                ):
                    raise cv.Invalid(
                        f"The UART '{uart_id}' is also used by '{domain}'. "
                        f"{owner} requires exclusive use of that UART.",
                        [conf_key],
                    )

    def reject_dummy_receiver(uart_conf: ConfigType) -> ConfigType:
        debug = uart_conf.get(CONF_DEBUG)
        if isinstance(debug, dict) and debug.get(CONF_DUMMY_RECEIVER):
            raise cv.Invalid(
                f"dummy_receiver reads this UART and drops the bytes {owner} should forward.",
                [CONF_DEBUG, CONF_DUMMY_RECEIVER],
            )
        return uart_conf

    fv.id_declaration_match_schema(reject_dummy_receiver)(config[conf_key])


async def register_uart_device(var, config):
    """Register a UART device, setting up all the internal values.

    This is a coroutine, you need to await it with an 'await' expression!
    """
    await cg.add_variable(var.set_uart_parent, config[CONF_UART_ID])


def new_uart_component(
    config: ConfigType, *args: Any
) -> Coroutine[Any, Any, cg.MockObj]:
    """Create a component on a UART bus: construct, register, attach to the bus.

    Extra args go to the constructor.
    """
    return cg.new_bus_component(register_uart_device, config, *args)


automation.register_apply_action(
    "uart.write",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(UARTComponent),
            cv.Required(CONF_DATA): cv.templatable(validate_raw_payload),
        },
        key=CONF_DATA,
    ),
    # A constant stays in flash: write_array_progmem copies it out in chunks on ESP8266
    automation.ApplyBytes(
        CONF_DATA, "write_array({})", progmem_target="write_array_progmem({})"
    ),
)


def request_tx_break() -> None:
    """Compile in UARTComponent::set_tx_break() for a component that holds the TX line low."""
    cg.add_define("USE_UART_TX_BREAK")


def request_load_settings() -> None:
    """Compile in UARTComponent::load_settings() on LibreTiny for a component that calls it.

    ESP8266, ESP32 and nRF52 always have it. On LibreTiny it costs flash on every
    UART, so only the configs with a caller get it.
    """
    if CORE.is_libretiny:
        cg.add_define("USE_UART_LOAD_SETTINGS")


def validate_tx_break(bus: ConfigType, path: list[str], what: str) -> None:
    """Final validation for a component that holds TX of ``bus`` low: rejects what set_tx_break() refuses.

    ``what`` starts each message, ``path`` is where the errors point.
    """
    if str(bus[CONF_ID].type) not in TX_BREAK_UART_CLASSES:
        raise cv.Invalid(
            f"{what} requires a UART that can hold {CONF_TX_PIN} low, "
            f"the UART of this platform cannot",
            path=path,
        )
    if CONF_TX_PIN not in bus:
        raise cv.Invalid(f"{what} requires a UART bus with a {CONF_TX_PIN}", path=path)
    if bus[CONF_TX_PIN].get(CONF_INVERTED, False):
        raise cv.Invalid(
            f"{what} requires a UART bus with a {CONF_TX_PIN} that is not inverted",
            path=path,
        )
    if CORE.is_libretiny:
        from esphome.components.libretiny import (
            get_hardware_uarts,
            get_libretiny_board,
            has_software_serial,
        )

        # pin flags move the bus to SoftwareSerial where the family has it, and that cannot hold TX low
        if has_software_serial():
            for pin in (CONF_TX_PIN, CONF_RX_PIN):
                if pin in bus and any(
                    bus[pin][CONF_MODE].get(flag)
                    for flag in (CONF_OPEN_DRAIN, CONF_PULLUP, CONF_PULLDOWN)
                ):
                    raise cv.Invalid(
                        f"{what} requires a hardware UART: remove "
                        f"{CONF_OPEN_DRAIN}, {CONF_PULLUP} and {CONF_PULLDOWN} from the {pin}",
                        path=path,
                    )
        # so do pins that no hardware UART of the board takes
        if libretiny_uses_software_serial(bus):
            raise cv.Invalid(
                f"{what} requires a hardware UART: the board has none on these pins",
                path=path,
            )
        # a board without pin data is matched to a hardware UART only at boot
        if has_software_serial() and not get_hardware_uarts():
            _LOGGER.warning(
                "%s needs a hardware UART, and board %s has no pin data to check the pins of %s. "
                "On SoftwareSerial TX cannot be held low and the request is refused at run time.",
                what,
                get_libretiny_board(),
                bus[CONF_ID],
            )
        # the break is refused on the port the logger writes to
        if (shared := libretiny_logger_shares_port(bus)) is None:
            _LOGGER.warning(
                "%s needs a UART that the logger does not write to and the port of the logger "
                "or of %s on board %s cannot be determined. TX cannot be held low on the port of the logger "
                "and the request is refused at run time.",
                what,
                bus[CONF_ID],
                get_libretiny_board(),
            )
    # ESP8266: a logger on UART0 writes while TX is held low
    elif CORE.is_esp8266:
        shared = esp8266_logger_shares_port(bus)
    else:
        shared = False
    if shared:
        raise cv.Invalid(
            f"{what} requires a UART that the logger does not write to.  "
            f"Set the logger {CONF_BAUD_RATE} to 0 or move it to another hardware_uart",
            path=path,
        )


@coroutine_with_priority(CoroPriority.FINAL)
async def final_step():
    """Final code generation step to configure optional UART features."""
    if CORE.is_esp32 or CORE.is_esp8266:
        # Wake-on-RX is essentially free (just an ISR function pointer
        # registration on ESP32, an inline flag set on ESP8266 software
        # serial) — enable by default to reduce RX buffer overflow risk by
        # waking the main loop immediately when data arrives.
        cg.add_define("USE_UART_WAKE_LOOP_ON_RX")


_platform_filter = filter_source_files_from_platform(
    {
        "uart_component_esp_idf.cpp": {
            PlatformFramework.ESP32_IDF,
            PlatformFramework.ESP32_ARDUINO,
        },
        "uart_component_esp8266.cpp": {PlatformFramework.ESP8266_ARDUINO},
        "uart_component_host.cpp": {PlatformFramework.HOST_NATIVE},
        "uart_component_rp2.cpp": {PlatformFramework.RP2_ARDUINO},
        "uart_component_zephyr.cpp": {PlatformFramework.NRF52_ZEPHYR},
        "uart_component_libretiny.cpp": {
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
    }
)

# uart_debugger.cpp is fully #ifdef'd on USE_UART_DEBUGGER, set only when a
# debug block is configured. uart_component_rp2.cpp names Serial1 and Serial2,
# which links arduino-pico's SerialUART objects even when nothing uses them.
_define_filter = filter_source_files_from_defines(
    {
        "uart_debugger.cpp": "USE_UART_DEBUGGER",
        "uart_component_rp2.cpp": "USE_UART_HARDWARE",
    }
)


def FILTER_SOURCE_FILES() -> list[str]:
    return _platform_filter() + _define_filter()

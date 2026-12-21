import functools
import logging
import re
from typing import Any

from esphome import automation
from esphome.automation import LambdaAction, StatelessLambdaAction
import esphome.codegen as cg
from esphome.config_helpers import filter_source_files_from_platform
import esphome.config_validation as cv
from esphome.const import (
    CONF_ARGS,
    CONF_BAUD_RATE,
    CONF_DEASSERT_RTS_DTR,
    CONF_FORMAT,
    CONF_HARDWARE_UART,
    CONF_ID,
    CONF_LEVEL,
    CONF_LOGGER,
    CONF_LOGS,
    CONF_ON_MESSAGE,
    CONF_TAG,
    CONF_TX_BUFFER_SIZE,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_LN882X,
    PLATFORM_NRF52,
    PLATFORM_RP2,
    PLATFORM_RTL87XX,
    PlatformFramework,
)
from esphome.core import CORE, ID, CoroPriority, Lambda, coroutine_with_priority
from esphome.cpp_generator import MockObj, TemplateArgsType
import esphome.final_validate as fv
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@esphome/core"]
DOMAIN = "logger"
_CONSOLE_RX_BUFFER_SIZE = "console_rx_buffer_size"
_CONSOLE_RX_EMITTED = "console_rx_emitted"
logger_ns = cg.esphome_ns.namespace("logger")
LOG_LEVELS = {
    "NONE": cg.global_ns.ESPHOME_LOG_LEVEL_NONE,
    "ERROR": cg.global_ns.ESPHOME_LOG_LEVEL_ERROR,
    "WARN": cg.global_ns.ESPHOME_LOG_LEVEL_WARN,
    "INFO": cg.global_ns.ESPHOME_LOG_LEVEL_INFO,
    "DEBUG": cg.global_ns.ESPHOME_LOG_LEVEL_DEBUG,
    "VERBOSE": cg.global_ns.ESPHOME_LOG_LEVEL_VERBOSE,
    "VERY_VERBOSE": cg.global_ns.ESPHOME_LOG_LEVEL_VERY_VERBOSE,
}

LOG_LEVEL_TO_ESP_LOG = {
    "ERROR": cg.global_ns.ESP_LOGE,
    "WARN": cg.global_ns.ESP_LOGW,
    "INFO": cg.global_ns.ESP_LOGI,
    "DEBUG": cg.global_ns.ESP_LOGD,
    "VERBOSE": cg.global_ns.ESP_LOGV,
    "VERY_VERBOSE": cg.global_ns.ESP_LOGVV,
}

LOG_LEVEL_SEVERITY = [
    "NONE",
    "ERROR",
    "WARN",
    "INFO",
    "CONFIG",
    "DEBUG",
    "VERBOSE",
    "VERY_VERBOSE",
]

UART0 = "UART0"
UART1 = "UART1"
UART2 = "UART2"
UART0_SWAP = "UART0_SWAP"
USB_SERIAL_JTAG = "USB_SERIAL_JTAG"
USB_CDC = "USB_CDC"
DEFAULT = "DEFAULT"

CONF_BOOT_LOG_BUFFER_SIZE = "boot_log_buffer_size"
CONF_BOOT_LOG_LEVEL = "boot_log_level"
CONF_BOOT_LOGS = "boot_logs"
CONF_INITIAL_LEVEL = "initial_level"
CONF_LOGGER_ID = "logger_id"
CONF_ESP8266_STORE_LOG_STRINGS_IN_FLASH = "esp8266_store_log_strings_in_flash"
CONF_RUNTIME_TAG_LEVELS = "runtime_tag_levels"
CONF_TASK_LOG_BUFFER_SIZE = "task_log_buffer_size"
CONF_WAIT_FOR_CDC = "wait_for_cdc"
CONF_EARLY_MESSAGE = "early_message"

UART_SELECTION_ESP8266 = [UART0, UART0_SWAP, UART1]

UART_SELECTION_RP2040 = [USB_CDC, UART0, UART1]

UART_SELECTION_NRF52 = [USB_CDC, UART0]

# Read by device-builder
HARDWARE_UART_TO_UART_SELECTION = {
    UART0: logger_ns.UART_SELECTION_UART0,
    UART0_SWAP: logger_ns.UART_SELECTION_UART0_SWAP,
    UART1: logger_ns.UART_SELECTION_UART1,
    UART2: logger_ns.UART_SELECTION_UART2,
    USB_CDC: logger_ns.UART_SELECTION_USB_CDC,
    USB_SERIAL_JTAG: logger_ns.UART_SELECTION_USB_SERIAL_JTAG,
    DEFAULT: logger_ns.UART_SELECTION_DEFAULT,
}

HARDWARE_UART_TO_SERIAL = {
    PLATFORM_ESP8266: {
        UART0: cg.global_ns.Serial,
        UART0_SWAP: cg.global_ns.Serial,
        UART1: cg.global_ns.Serial1,
    },
    PLATFORM_RP2: {
        UART0: cg.global_ns.Serial1,
        UART1: cg.global_ns.Serial2,
        USB_CDC: cg.global_ns.Serial,
    },
}

is_log_level = cv.one_of(*LOG_LEVELS, upper=True)


@functools.cache
def _uart_selection_esp32() -> dict[str, list[str]]:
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
    )

    return {
        VARIANT_ESP32: [UART0, UART1, UART2],
        VARIANT_ESP32C2: [UART0, UART1],
        VARIANT_ESP32C3: [UART0, UART1, USB_CDC, USB_SERIAL_JTAG],
        VARIANT_ESP32C5: [UART0, UART1, USB_CDC, USB_SERIAL_JTAG],
        VARIANT_ESP32C6: [UART0, UART1, USB_CDC, USB_SERIAL_JTAG],
        VARIANT_ESP32C61: [UART0, UART1, USB_CDC, USB_SERIAL_JTAG],
        VARIANT_ESP32H2: [UART0, UART1, USB_CDC, USB_SERIAL_JTAG],
        VARIANT_ESP32H4: [UART0, UART1, USB_CDC, USB_SERIAL_JTAG],
        VARIANT_ESP32H21: [UART0, UART1, USB_SERIAL_JTAG],
        VARIANT_ESP32P4: [UART0, UART1, USB_CDC, USB_SERIAL_JTAG],
        VARIANT_ESP32S2: [UART0, UART1, USB_CDC],
        VARIANT_ESP32S3: [UART0, UART1, USB_CDC, USB_SERIAL_JTAG],
        VARIANT_ESP32S31: [UART0, UART1, USB_CDC, USB_SERIAL_JTAG],
    }


@functools.cache
def _uart_selection_libretiny() -> dict[str, list[str]]:
    from esphome.components.libretiny.const import (
        COMPONENT_BK72XX,
        COMPONENT_LN882X,
        COMPONENT_RTL87XX,
    )

    return {
        COMPONENT_BK72XX: [DEFAULT, UART1, UART2],
        COMPONENT_LN882X: [DEFAULT, UART0, UART1, UART2],
        COMPONENT_RTL87XX: [DEFAULT, UART0, UART1, UART2],
    }


# These tables are introspected by external tooling (esphome/device-builder);
# built on access so the platform packages stay out of module import.
_LAZY_UART_SELECTION_TABLES = {
    "UART_SELECTION_ESP32": _uart_selection_esp32,
    "UART_SELECTION_LIBRETINY": _uart_selection_libretiny,
}


def __getattr__(name: str) -> dict[str, list[str]]:
    if (table := _LAZY_UART_SELECTION_TABLES.get(name)) is not None:
        return table()
    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")


def __dir__() -> list[str]:
    return [*globals(), *_LAZY_UART_SELECTION_TABLES]


def uart_selection(value: Any) -> str:
    if CORE.is_esp32:
        from esphome.components.esp32 import get_esp32_variant

        uart_selection_esp32 = _uart_selection_esp32()
        variant = get_esp32_variant()
        if variant in uart_selection_esp32:
            return cv.one_of(*uart_selection_esp32[variant], upper=True)(value)
    if CORE.is_esp8266:
        return cv.one_of(*UART_SELECTION_ESP8266, upper=True)(value)
    if CORE.is_rp2:
        return cv.one_of(*UART_SELECTION_RP2040, upper=True)(value)
    if CORE.is_libretiny:
        from esphome.components.libretiny import (
            get_libretiny_component,
            get_libretiny_family,
        )

        uart_selection_libretiny = _uart_selection_libretiny()
        family = get_libretiny_family()
        if family in uart_selection_libretiny:
            return cv.one_of(*uart_selection_libretiny[family], upper=True)(value)
        component = get_libretiny_component()
        if component in uart_selection_libretiny:
            return cv.one_of(*uart_selection_libretiny[component], upper=True)(value)
    if CORE.is_host:
        raise cv.Invalid("Uart selection not valid for host platform")
    if CORE.is_nrf52:
        from esphome.components.nrf52.const import VARIANTS_WITHOUT_USB
        from esphome.components.nrf52.framework import get_nrf52_variant

        if get_nrf52_variant() in VARIANTS_WITHOUT_USB:
            return cv.one_of(UART0, upper=True)(value)
        return cv.one_of(*UART_SELECTION_NRF52, upper=True)(value)
    raise NotImplementedError


def _nrf52_board_default_uart(config: ConfigType) -> ConfigType:
    """Default to UART0 on nRF52 boards whose USB port is a debugger's serial bridge."""
    if CORE.is_nrf52 and CONF_HARDWARE_UART not in config:
        from esphome.components.nrf52.boards import BOARDS_WITH_UART_CONSOLE
        from esphome.components.nrf52.framework import get_nrf52_board

        if get_nrf52_board() in BOARDS_WITH_UART_CONSOLE:
            return {**config, CONF_HARDWARE_UART: UART0}
    return config


def _zephyr_uart0_label() -> str:
    """The devicetree label of UART0."""
    from esphome.components.nrf52.const import VARIANT_CONSOLE_UART
    from esphome.components.nrf52.framework import get_nrf52_variant

    return VARIANT_CONSOLE_UART.get(get_nrf52_variant(), "uart0")


def validate_local_no_higher_than_global(config: ConfigType) -> ConfigType:
    # A level more verbose than the global one is compiled out, so it could never log or be captured
    global_level = config[CONF_LEVEL]
    global_level_index = LOG_LEVEL_SEVERITY.index(global_level)
    config.setdefault(
        CONF_BOOT_LOG_LEVEL,
        min("WARN", global_level, key=LOG_LEVEL_SEVERITY.index),
    )
    errs = []
    for key in (CONF_LOGS, CONF_BOOT_LOGS):
        for tag, level in config.get(key, {}).items():
            if LOG_LEVEL_SEVERITY.index(level) > global_level_index:
                errs.append(
                    cv.Invalid(
                        f"The configured log level for {tag} ({level}) must not be less severe than the global log level ({global_level})",
                        [key, tag],
                    )
                )
    # Capture runs after the per-tag filter, so a boot level above the tag's own level keeps nothing
    tag_levels = config.get(CONF_LOGS, {})
    for tag, level in config.get(CONF_BOOT_LOGS, {}).items():
        tag_level = tag_levels.get(tag)
        if tag_level is not None and LOG_LEVEL_SEVERITY.index(
            level
        ) > LOG_LEVEL_SEVERITY.index(tag_level):
            errs.append(
                cv.Invalid(
                    f"The boot log level for {tag} ({level}) must not be less severe than its log level ({tag_level})",
                    [CONF_BOOT_LOGS, tag],
                )
            )
    boot_level = config[CONF_BOOT_LOG_LEVEL]
    if LOG_LEVEL_SEVERITY.index(boot_level) > global_level_index:
        errs.append(
            cv.Invalid(
                f"The boot log level ({boot_level}) must not be less severe than the global log level ({global_level})",
                [CONF_BOOT_LOG_LEVEL],
            )
        )
    if config[CONF_BOOT_LOGS] and config[CONF_BOOT_LOG_BUFFER_SIZE] == 0:
        errs.append(
            cv.Invalid(
                "boot_logs has no effect without boot_log_buffer_size",
                [CONF_BOOT_LOGS],
            )
        )
    if errs:
        raise cv.MultipleInvalid(errs)
    return config


def validate_initial_no_higher_than_global(config: ConfigType) -> ConfigType:
    if initial_level := config.get(CONF_INITIAL_LEVEL):
        global_level = config[CONF_LEVEL]
        if LOG_LEVEL_SEVERITY.index(initial_level) > LOG_LEVEL_SEVERITY.index(
            global_level
        ):
            raise cv.Invalid(
                f"The initial log level ({initial_level}) must not be less severe than the global log level ({global_level})",
                [CONF_INITIAL_LEVEL],
            )
    return config


def warn_ram_log_strings(config: ConfigType) -> ConfigType:
    # Remove before 2027.4.0
    if config.get(CONF_ESP8266_STORE_LOG_STRINGS_IN_FLASH) is False:
        _LOGGER.warning(
            "'%s: false' is ignored and will be rejected in 2027.4.0. Log format strings "
            "always stay in flash now; copying them into RAM gave no speed gain and the "
            "lost RAM caused crashes. Remove the option",
            CONF_ESP8266_STORE_LOG_STRINGS_IN_FLASH,
        )
    return config


def validate_task_log_buffer_alignment(value: int) -> int:
    # ESP-IDF rejects a no-split ring buffer whose size is not a multiple of 4
    if CORE.is_esp32 and value % 4:
        raise cv.Invalid(
            f"{CONF_TASK_LOG_BUFFER_SIZE} must be a multiple of 4 on ESP32"
        )
    return value


def validate_wait_for_cdc(config: ConfigType) -> ConfigType:
    if config.get(CONF_WAIT_FOR_CDC) and config.get(CONF_HARDWARE_UART) != USB_CDC:
        raise cv.Invalid("wait_for_cdc requires hardware_uart: USB_CDC")
    return config


Logger = logger_ns.class_("Logger", cg.Component)


CONFIG_SCHEMA = cv.All(
    _nrf52_board_default_uart,
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(Logger),
            cv.Optional(CONF_BAUD_RATE, default=115200): cv.positive_int,
            cv.Optional(CONF_TX_BUFFER_SIZE, default=512): cv.All(
                cv.validate_bytes, cv.int_range(min=160, max=65535)
            ),
            cv.Optional(CONF_DEASSERT_RTS_DTR, default=False): cv.boolean,
            cv.Optional(CONF_BOOT_LOG_BUFFER_SIZE, default=0): cv.All(
                cv.validate_bytes,
                cv.Any(
                    cv.int_(0),  # Disabled
                    cv.int_range(min=512, max=16384),
                ),
            ),
            cv.Optional(CONF_BOOT_LOG_LEVEL): is_log_level,
            cv.Optional(CONF_BOOT_LOGS, default={}): cv.Schema(
                {
                    cv.string: is_log_level,
                }
            ),
            cv.SplitDefault(
                CONF_TASK_LOG_BUFFER_SIZE,
                esp32=768,  # Default: 768 bytes (~5-6 messages with 70-byte text plus thread names)
                bk72xx=768,
                ln882x=768,
                rtl87xx=768,
                nrf52=768,
            ): cv.All(
                cv.only_on(
                    [
                        PLATFORM_ESP32,
                        PLATFORM_BK72XX,
                        PLATFORM_LN882X,
                        PLATFORM_RTL87XX,
                        PLATFORM_NRF52,
                    ]
                ),
                cv.validate_bytes,
                cv.Any(
                    cv.int_(0),  # Disabled
                    cv.int_range(
                        min=640,  # Min: ~4-5 messages with 70-byte text plus thread names
                        max=32768,  # Max: Depends on message sizes, typically ~300 messages with default size
                    ),
                ),
                validate_task_log_buffer_alignment,
            ),
            cv.SplitDefault(
                CONF_HARDWARE_UART,
                esp8266=UART0,
                esp32=UART0,
                esp32_c2=UART0,
                esp32_c3=USB_SERIAL_JTAG,
                esp32_c5=USB_SERIAL_JTAG,
                esp32_c6=USB_SERIAL_JTAG,
                esp32_c61=USB_SERIAL_JTAG,
                esp32_h2=USB_SERIAL_JTAG,
                esp32_h4=USB_SERIAL_JTAG,
                esp32_h21=USB_SERIAL_JTAG,
                esp32_p4=USB_SERIAL_JTAG,
                esp32_s2=USB_CDC,
                esp32_s3=USB_SERIAL_JTAG,
                esp32_s31=USB_SERIAL_JTAG,
                rp2=USB_CDC,
                bk72xx=DEFAULT,
                ln882x=DEFAULT,
                rtl87xx=DEFAULT,
                nrf52=USB_CDC,
                nrf52_54lm20=USB_CDC,
                # No USB device on the nRF51822, the nRF52832 and the nRF54L15
                nrf52_51822=UART0,
                nrf52_52832=UART0,
                nrf52_54l15=UART0,
            ): cv.All(
                cv.only_on(
                    [
                        PLATFORM_ESP8266,
                        PLATFORM_ESP32,
                        PLATFORM_RP2,
                        PLATFORM_BK72XX,
                        PLATFORM_LN882X,
                        PLATFORM_RTL87XX,
                        PLATFORM_NRF52,
                    ]
                ),
                uart_selection,
            ),
            cv.Optional(CONF_LEVEL, default="DEBUG"): is_log_level,
            cv.Optional(CONF_LOGS, default={}): cv.Schema(
                {
                    cv.string: is_log_level,
                }
            ),
            cv.Optional(CONF_INITIAL_LEVEL): is_log_level,
            cv.Optional(CONF_RUNTIME_TAG_LEVELS, default=False): cv.boolean,
            cv.Optional(CONF_ON_MESSAGE): automation.validate_automation(
                {
                    cv.Optional(CONF_LEVEL, default="WARN"): is_log_level,
                }
            ),
            cv.SplitDefault(
                CONF_ESP8266_STORE_LOG_STRINGS_IN_FLASH, esp8266=True
            ): cv.All(cv.only_on_esp8266, cv.boolean),
            cv.SplitDefault(CONF_WAIT_FOR_CDC, nrf52=False): cv.All(
                cv.only_on(PLATFORM_NRF52),
                cv.boolean,
            ),
            cv.SplitDefault(CONF_EARLY_MESSAGE, nrf52=False): cv.All(
                cv.only_on(PLATFORM_NRF52), cv.boolean
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    validate_local_no_higher_than_global,
    validate_initial_no_higher_than_global,
    validate_wait_for_cdc,
    warn_ram_log_strings,
)


def configured_hardware_uart() -> str | None:
    """Return the logger's hardware_uart, even with serial logging off, for final validation.

    On ESP32 a USB console is set up from it whatever the baud rate. None without a logger or on a
    platform with no hardware_uart, such as host.
    """
    if (config := fv.full_config.get().get(CONF_LOGGER)) is None:
        return None
    return config.get(CONF_HARDWARE_UART)


def serial_hardware_uart() -> str | None:
    """Return the hardware UART the logger writes to, for final validation.

    None without a logger, with serial logging off, or on a platform with no hardware_uart, such as host.
    """
    config = fv.full_config.get().get(CONF_LOGGER)
    if config is None or config[CONF_BAUD_RATE] == 0:
        return None
    return config.get(CONF_HARDWARE_UART)


def _final_validate(config: ConfigType) -> None:
    # Serial logging over USB CDC writes to CDC ACM port 0 with uart_poll_out()
    if (
        CORE.is_nrf52
        and config[CONF_BAUD_RATE] != 0
        and config.get(CONF_HARDWARE_UART) == USB_CDC
    ):
        from esphome.components.zephyr import zephyr_claim_cdc_acm

        zephyr_claim_cdc_acm(0, "logger", write_only=True)
    if CORE.is_libretiny and config[CONF_BAUD_RATE] != 0:
        _validate_libretiny_uart_pins(config[CONF_HARDWARE_UART])


def _validate_libretiny_uart_pins(hardware_uart: str) -> None:
    """Reject a port with pin choices but no default; opening it hangs at boot (BW15 UART1)."""
    from esphome.components.libretiny import get_board_pins, get_libretiny_board

    if not hardware_uart.startswith("UART"):
        return
    board = get_libretiny_board()
    prefix = f"SERIAL{hardware_uart[-1]}_"
    port_pins = [pin for pin in get_board_pins() if pin.startswith(prefix)]
    # A port the board lacks falls back to the default one at boot
    if port_pins and f"{prefix}TX" not in port_pins:
        raise cv.Invalid(
            f"Board {board} has no default pins for {hardware_uart}; "
            "choose another hardware_uart",
            path=[CONF_HARDWARE_UART],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


@coroutine_with_priority(CoroPriority.EARLY_INIT)
async def to_code(config: ConfigType) -> None:
    baud_rate: int = config[CONF_BAUD_RATE]
    level = config[CONF_LEVEL]
    CORE.data.setdefault(DOMAIN, {})[CONF_LEVEL] = level
    tx_buffer_size = config[CONF_TX_BUFFER_SIZE]
    cg.add_define("ESPHOME_LOGGER_TX_BUFFER_SIZE", tx_buffer_size)
    # The host has a fixed 64 slots
    task_log_buffer_size = (
        64 if CORE.is_host else config.get(CONF_TASK_LOG_BUFFER_SIZE, 0)
    )
    if task_log_buffer_size > 0:
        cg.add_define("USE_ESPHOME_TASK_LOG_BUFFER")
        cg.add_define("ESPHOME_TASK_LOG_BUFFER_SIZE", task_log_buffer_size)
    log = cg.new_Pvariable(
        config[CONF_ID],
        baud_rate,
    )
    # Boot log buffer: early lines kept for the logger.replay_boot_logs action
    if (boot_log_buffer_size := config[CONF_BOOT_LOG_BUFFER_SIZE]) > 0:
        boot_level = config[CONF_BOOT_LOG_LEVEL]
        boot_logs_config = config[CONF_BOOT_LOGS]
        # The most verbose level any tag keeps, so lines above it skip the per-tag lookup
        max_level = max(
            [boot_level, *boot_logs_config.values()], key=LOG_LEVEL_SEVERITY.index
        )
        cg.add_define("USE_LOGGER_BOOT_LOG_BUFFER")
        cg.add_define("ESPHOME_LOGGER_BOOT_LOG_BUFFER_SIZE", boot_log_buffer_size)
        # Define values must be hashable, so the level expressions go in as raw text
        cg.add_define(
            "ESPHOME_LOGGER_BOOT_LOG_LEVEL",
            cg.RawExpression(str(LOG_LEVELS[boot_level])),
        )
        cg.add_define(
            "ESPHOME_LOGGER_BOOT_LOG_MAX_LEVEL",
            cg.RawExpression(str(LOG_LEVELS[max_level])),
        )
        if boot_logs_config:
            cg.add_define("USE_LOGGER_BOOT_LOG_PER_TAG_LEVELS")
            for tag, log_level in boot_logs_config.items():
                cg.add(log.set_boot_log_level(tag, LOG_LEVELS[log_level]))
    if CORE.is_esp32 or CORE.is_host:
        cg.add(log.create_pthread_key())
    if (hardware_uart := config.get(CONF_HARDWARE_UART)) is not None:
        cg.add_define(f"USE_LOGGER_UART_SELECTION_{hardware_uart}")
        cg.add_define(
            "ESPHOME_LOGGER_UART_SELECTION",
            cg.RawExpression(f"logger::UART_SELECTION_{hardware_uart}"),
        )
        # ESP8266 without serial logging never opens a port
        cg.add_define(
            "ESPHOME_LOGGER_UART_NAME",
            "NONE" if CORE.is_esp8266 and baud_rate == 0 else hardware_uart,
        )
    # pre_setup() sets global_logger and must run before any other code
    # that may call ESP_LOG* (e.g. setup_preferences contains ESP_LOGVV).
    cg.add(log.pre_setup())
    initial_level = LOG_LEVELS[config.get(CONF_INITIAL_LEVEL, level)]
    cg.add(log.set_log_level(initial_level))

    # Schedule the rest of logger setup at DIAGNOSTICS priority, after
    # Application is constructed (CORE priority) but before most components.
    CORE.add_job(_late_logger_init, config)


@coroutine_with_priority(CoroPriority.DIAGNOSTICS)
async def _late_logger_init(config: ConfigType) -> None:
    """Finish logger setup after Application is constructed."""
    log = await cg.get_variable(config[CONF_ID])
    level = config[CONF_LEVEL]
    baud_rate: int = config[CONF_BAUD_RATE]
    if CORE.using_zephyr:
        from esphome.components.zephyr import zephyr_add_prj_conf

        task_log_buffer_size = config.get(CONF_TASK_LOG_BUFFER_SIZE, 0)
        if task_log_buffer_size > 0:
            zephyr_add_prj_conf("MPSC_PBUF", True)

    # Enable runtime tag levels if logs are configured or explicitly enabled
    logs_config = config[CONF_LOGS]
    if logs_config or config[CONF_RUNTIME_TAG_LEVELS]:
        cg.add_define("USE_LOGGER_RUNTIME_TAG_LEVELS")
        for tag, log_level in logs_config.items():
            cg.add(log.set_log_level(tag, LOG_LEVELS[log_level]))

    cg.add_define("USE_LOGGER")
    this_severity = LOG_LEVEL_SEVERITY.index(level)
    cg.add_build_flag(f"-DESPHOME_LOG_LEVEL={LOG_LEVELS[level]}")

    verbose_severity = LOG_LEVEL_SEVERITY.index("VERBOSE")
    very_verbose_severity = LOG_LEVEL_SEVERITY.index("VERY_VERBOSE")
    is_at_least_verbose = this_severity >= verbose_severity
    is_at_least_very_verbose = this_severity >= very_verbose_severity
    has_serial_logging = baud_rate != 0

    # Add defines for which Serial object is needed (allows linker to exclude unused)
    if CORE.is_esp8266:
        from esphome.components.esp8266.const import enable_serial, enable_serial1

        hw_uart = config.get(CONF_HARDWARE_UART, UART0)
        if not has_serial_logging:
            # No serial logging: stub out ROM ets_putc so stray output (newlib
            # stdout, lwIP diagnostics) cannot block on a slow or shared UART0.
            # ets_putc always writes to the physical UART and cannot be disabled
            # through uart_set_debug(); see __wrap_ets_putc in logger_esp8266.cpp.
            cg.add_build_flag("-Wl,--wrap=ets_putc")
        elif hw_uart in (UART0, UART0_SWAP):
            cg.add_define("USE_ESP8266_LOGGER_SERIAL")
            enable_serial()
        elif hw_uart == UART1:
            cg.add_define("USE_ESP8266_LOGGER_SERIAL1")
            enable_serial1()

    if (CORE.is_esp8266 or CORE.is_rp2) and has_serial_logging and is_at_least_verbose:
        debug_serial_port = HARDWARE_UART_TO_SERIAL[CORE.target_platform][
            config.get(CONF_HARDWARE_UART)
        ]
        cg.add_build_flag(f"-DDEBUG_ESP_PORT={debug_serial_port}")
        cg.add_build_flag("-DLWIP_DEBUG")
        DEBUG_COMPONENTS = {
            "HTTP_CLIENT",
            "HTTP_SERVER",
            "HTTP_UPDATE",
            "OTA",
            "SSL",
            "TLS_MEM",
            "UPDATER",
            "WIFI",
            # Spams logs too much:
            # 'MDNS_RESPONDER',
        }
        for comp in DEBUG_COMPONENTS:
            cg.add_build_flag(f"-DDEBUG_ESP_{comp}")
    if CORE.is_esp32 and is_at_least_verbose:
        cg.add_build_flag("-DCORE_DEBUG_LEVEL=5")
    if CORE.is_esp32 and is_at_least_very_verbose:
        cg.add_build_flag("-DENABLE_I2C_DEBUG_BUFFER")
    if CORE.is_esp32:
        from esphome.components.esp32 import (
            VARIANT_ESP32C2,
            VARIANT_ESP32S2,
            add_idf_sdkconfig_option,
            get_esp32_variant,
            idf_version,
        )

        if config[CONF_HARDWARE_UART] == USB_CDC:
            add_idf_sdkconfig_option("CONFIG_ESP_CONSOLE_USB_CDC", True)
        elif config[CONF_HARDWARE_UART] == USB_SERIAL_JTAG:
            add_idf_sdkconfig_option("CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG", True)
        # Log V2 formats centrally in esp_log() (~4KB flash, ~180B RAM). 6.1
        # adds CONSTRAINED_ENV_SAFE=n, keeping early/DRAM logs on
        # esp_rom_printf instead of pulling ~1.2KB esp_rom_vprintf into IRAM.
        # S2/C2 have a ROM vprintf, so IDF forces CONSTRAINED_ENV_SAFE=1 and
        # cache-off DRAM logs would reach the flash-resident wrapper; keep V1.
        if (
            CORE.using_toolchain_esp_idf
            and idf_version() >= cv.Version(6, 1, 0)
            and get_esp32_variant() not in (VARIANT_ESP32C2, VARIANT_ESP32S2)
        ):
            add_idf_sdkconfig_option("CONFIG_LOG_VERSION_1", False)
            add_idf_sdkconfig_option("CONFIG_LOG_VERSION_2", True)
            add_idf_sdkconfig_option("CONFIG_LOG_API_CONSTRAINED_ENV_SAFE", False)
            cg.add_define("USE_ESP32_LOG_V2")
            # --wrap: a strong definition collides; see logger_esp32.cpp
            cg.add_build_flag("-Wl,--wrap=esp_log_format")
    # Zephyr polls the USB port only when it logs there
    if (
        CORE.using_zephyr
        and has_serial_logging
        and config[CONF_HARDWARE_UART] == USB_CDC
    ):
        cg.add_define("USE_LOGGER_ZEPHYR_CDC_LOOP")
    # Define platform support flags for components that need auto-detection
    try:
        uart_selection(USB_SERIAL_JTAG)
        cg.add_define("USE_LOGGER_USB_SERIAL_JTAG")
        # USB Serial JTAG code is compiled when platform supports it.
        # Enable secondary USB serial JTAG console so the VFS functions are available.
        if (
            CORE.is_esp32
            and config[CONF_HARDWARE_UART] != USB_SERIAL_JTAG
            and has_serial_logging
        ):
            from esphome.components.esp32 import (
                require_usb_serial_jtag_secondary,
                require_vfs_termios,
            )

            require_usb_serial_jtag_secondary()
            require_vfs_termios()
    except cv.Invalid:
        pass
    try:
        uart_selection(USB_CDC)
        cg.add_define("USE_LOGGER_USB_CDC")
    except cv.Invalid:
        pass

    if config.get(CONF_WAIT_FOR_CDC):
        cg.add_define("USE_LOGGER_WAIT_FOR_CDC")
    if config.get(CONF_EARLY_MESSAGE):
        cg.add_define("USE_LOGGER_EARLY_MESSAGE")

    if CORE.is_nrf52:
        from esphome.components.zephyr import zephyr_add_overlay, zephyr_add_prj_conf

        # esphome implement own fatal error handler which save PC/LR before reset
        zephyr_add_prj_conf("RESET_ON_FATAL_ERROR", False)
        zephyr_add_prj_conf("THREAD_LOCAL_STORAGE", True)
        cg.add_define(
            "ESPHOME_LOGGER_UART0_NODE", cg.RawExpression(_zephyr_uart0_label())
        )
        if has_serial_logging:
            zephyr_add_prj_conf("SERIAL", True)
            if config[CONF_HARDWARE_UART] == UART0:
                zephyr_add_overlay(
                    f"""&{_zephyr_uart0_label()} {{ status = "okay";}};"""
                )
            if config[CONF_HARDWARE_UART] == UART1:
                zephyr_add_overlay("""&uart1 { status = "okay";};""")
            if config[CONF_HARDWARE_UART] == USB_CDC:
                zephyr_add_prj_conf("UART_LINE_CTRL", True)

    # Register at end for safe mode
    await cg.register_component(log, config)

    args = [
        (cg.uint8, "level"),
        (cg.const_char_ptr, "tag"),
        (cg.const_char_ptr, "message"),
    ]
    for conf in config.get(CONF_ON_MESSAGE, []):
        request_log_listener()  # Each on_message automation needs a listener slot
        fn = await automation.build_trigger_callback(args, conf, args)
        level = LOG_LEVEL_SEVERITY.index(conf[CONF_LEVEL])
        cg.add(log.add_log_callback(logger_ns.OnMessageForwarder.template(level, fn)()))


def validate_printf(value: ConfigType) -> ConfigType:
    # https://stackoverflow.com/questions/30011379/how-can-i-parse-a-c-format-string-in-python
    cfmt = r"""
    (                                   # start of capture group 1
    %                                   # literal "%"
    (?:[-+0 #]{0,5})                    # optional flags
    (?:\d+|\*)?                         # width
    (?:\.(?:\d+|\*))?                   # precision
    (?:hh|h|ll|l|j|z|t|L|w|I|I32|I64)?  # size
    [cCdiouxXeEfgGaAnpsSZ]              # type
    )
    """
    # An escaped %% is literal text, not a conversion. Drop the escapes first:
    # the flag class matches a space, so "100%% done" would otherwise be found
    # as the conversion "% d".
    matches = re.findall(cfmt, value[CONF_FORMAT].replace("%%", ""), flags=re.VERBOSE)
    if len(matches) != len(value[CONF_ARGS]):
        raise cv.Invalid(
            f"Found {len(matches)} printf-patterns ({', '.join(matches)}), but {len(value[CONF_ARGS])} args were given!"
        )
    return value


CONF_LOGGER_LOG = "logger.log"
LOGGER_LOG_ACTION_SCHEMA = cv.All(
    cv.maybe_simple_value(
        {
            cv.GenerateID(CONF_LOGGER_ID): cv.use_id(Logger),
            cv.Required(CONF_FORMAT): cv.string,
            cv.Optional(CONF_ARGS, default=list): cv.ensure_list(cv.lambda_),
            cv.Optional(CONF_LEVEL, default="DEBUG"): cv.one_of(
                *LOG_LEVEL_TO_ESP_LOG, upper=True
            ),
            cv.Optional(CONF_TAG, default="main"): cv.string,
        },
        validate_printf,
        key=CONF_FORMAT,
    )
)


@automation.register_action(
    CONF_LOGGER_LOG, LambdaAction, LOGGER_LOG_ACTION_SCHEMA, synchronous=True
)
async def logger_log_action_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    esp_log = LOG_LEVEL_TO_ESP_LOG[config[CONF_LEVEL]]
    args_ = [cg.RawExpression(str(x)) for x in config[CONF_ARGS]]

    text = str(cg.statement(esp_log(config[CONF_TAG], config[CONF_FORMAT], *args_)))

    lambda_ = await cg.process_lambda(Lambda(text), args, return_type=cg.void)
    return automation.new_lambda_pvariable(
        action_id, lambda_, StatelessLambdaAction, template_arg
    )


@automation.register_action(
    "logger.set_level",
    LambdaAction,
    cv.maybe_simple_value(
        {
            cv.GenerateID(CONF_LOGGER_ID): cv.use_id(Logger),
            cv.Required(CONF_LEVEL): is_log_level,
            cv.Optional(CONF_TAG): cv.string,
        },
        key=CONF_LEVEL,
    ),
    synchronous=True,
)
async def logger_set_level_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    level = LOG_LEVELS[config[CONF_LEVEL]]
    logger = await cg.get_variable(config[CONF_LOGGER_ID])
    if tag := config.get(CONF_TAG):
        cg.add_define("USE_LOGGER_RUNTIME_TAG_LEVELS")
        text = str(cg.statement(logger.set_log_level(tag, level)))
    else:
        text = str(cg.statement(logger.set_log_level(level)))

    lambda_ = await cg.process_lambda(Lambda(text), args, return_type=cg.void)
    return automation.new_lambda_pvariable(
        action_id, lambda_, StatelessLambdaAction, template_arg
    )


automation.register_apply_action(
    "logger.replay_boot_logs",
    automation.maybe_conf(
        CONF_LOGGER_ID,
        {
            cv.GenerateID(CONF_LOGGER_ID): cv.use_id(Logger),
        },
    ),
    automation.ApplyCall("replay_boot_logs()"),
    id_key=CONF_LOGGER_ID,
)


FILTER_SOURCE_FILES = filter_source_files_from_platform(
    {
        "logger_esp32.cpp": {
            PlatformFramework.ESP32_ARDUINO,
            PlatformFramework.ESP32_IDF,
        },
        "logger_esp8266.cpp": {PlatformFramework.ESP8266_ARDUINO},
        "logger_host.cpp": {PlatformFramework.HOST_NATIVE},
        "logger_rp2.cpp": {PlatformFramework.RP2_ARDUINO},
        "logger_libretiny.cpp": {
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
        "logger_zephyr.cpp": {PlatformFramework.NRF52_ZEPHYR},
        "task_log_buffer_esp32.cpp": {
            PlatformFramework.ESP32_ARDUINO,
            PlatformFramework.ESP32_IDF,
        },
        "task_log_buffer_host.cpp": {PlatformFramework.HOST_NATIVE},
        "task_log_buffer_libretiny.cpp": {
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
        "task_log_buffer_zephyr.cpp": {PlatformFramework.NRF52_ZEPHYR},
    }
)


async def request_tag_log_level(tag: str, level: str) -> None:
    """Quiet a noisy library tag; call from to_code.

    Skipped when `logger: logs:` sets the tag or the logger's level already drops it; never louder than
    `initial_level`. ESP-IDF library tags need ESP-IDF Log V2 (6.1+, not ESP32-C2/S2); otherwise they log as
    `esp-idf`.
    """
    if (
        (config := CORE.config.get(DOMAIN)) is None
        or tag in config[CONF_LOGS]
        or LOG_LEVEL_SEVERITY.index(config[CONF_LEVEL])
        <= LOG_LEVEL_SEVERITY.index(level)
    ):
        return
    # Kept as a tag level, so it still holds when the level is raised at run time
    level = min(
        level, config.get(CONF_INITIAL_LEVEL, level), key=LOG_LEVEL_SEVERITY.index
    )
    cg.add_define("USE_LOGGER_RUNTIME_TAG_LEVELS")
    log = await cg.get_variable(config[CONF_ID])
    cg.add(log.set_log_level(tag, LOG_LEVELS[level]))


def request_logger_level_listeners() -> None:
    """Request that logger level listeners be compiled in.

    Components that need to be notified about log level changes should call this
    function during their code generation. This enables Logger::add_level_callback().
    """
    cg.add_define("USE_LOGGER_LEVEL_LISTENERS")


_request_log_listener_slot = cg.slot_counter("ESPHOME_LOG_MAX_LISTENERS")


@coroutine_with_priority(CoroPriority.FINAL)
async def _emit_console_rx_buffer_size() -> None:
    data = CORE.data[DOMAIN]
    data[_CONSOLE_RX_EMITTED] = True
    cg.add_define(
        "ESPHOME_LOGGER_CONSOLE_RX_BUFFER_SIZE", data[_CONSOLE_RX_BUFFER_SIZE]
    )


def request_console(rx_buffer_size: int) -> None:
    """Compile in Logger::console_read() and console_write(); call from to_code.

    rx_buffer_size: bytes the caller lets arrive before it reads; the largest request wins. ESP32 raises it to the
    driver minimum, and LibreTiny and RP2 USB CDC keep their framework buffers. On ESP32 a USB_CDC logger only has a console
    where ESP-IDF sets CONFIG_ESP_CONSOLE_USB_CDC (targets with USB OTG); elsewhere, such as the C3, C6 or H2, both
    do nothing. Host and Zephyr have no console API.
    """
    data = CORE.data.setdefault(DOMAIN, {})
    if data.get(_CONSOLE_RX_EMITTED):
        raise ValueError(
            "request_console() after the buffer size was emitted; call it from to_code"
        )
    if _CONSOLE_RX_BUFFER_SIZE not in data:
        cg.add_define("USE_LOGGER_CONSOLE")
        CORE.add_job(_emit_console_rx_buffer_size)
    data[_CONSOLE_RX_BUFFER_SIZE] = max(
        data.get(_CONSOLE_RX_BUFFER_SIZE, 0), rx_buffer_size
    )


def request_log_listener() -> None:
    """Reserve a log listener slot; call once per listener from to_code."""
    cg.add_define("USE_LOG_LISTENERS")
    _request_log_listener_slot()

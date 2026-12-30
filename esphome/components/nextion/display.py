from dataclasses import dataclass

from esphome import automation
import esphome.codegen as cg
from esphome.components import display, esp32, uart
import esphome.config_validation as cv
from esphome.const import (
    CONF_BRIGHTNESS,
    CONF_ID,
    CONF_ON_TOUCH,
    CONF_UART_ID,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
)
from esphome.core import CORE, core_data_accessor
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import DOMAIN, Nextion, nextion_ref
from .base_component import (
    CONF_AUTO_WAKE_ON_TOUCH,
    CONF_COMMAND_SPACING,
    CONF_DUMP_DEVICE_INFO,
    CONF_EXIT_REPARSE_ON_START,
    CONF_MAX_COMMANDS_PER_LOOP,
    CONF_MAX_QUEUE_AGE,
    CONF_MAX_QUEUE_SIZE,
    CONF_ON_BUFFER_OVERFLOW,
    CONF_ON_CUSTOM_BINARY_SENSOR,
    CONF_ON_CUSTOM_SENSOR,
    CONF_ON_CUSTOM_SWITCH,
    CONF_ON_CUSTOM_TEXT_SENSOR,
    CONF_ON_PAGE,
    CONF_ON_SETUP,
    CONF_ON_SLEEP,
    CONF_ON_WAKE,
    CONF_SKIP_CONNECTION_HANDSHAKE,
    CONF_START_UP_PAGE,
    CONF_STARTUP_OVERRIDE_MS,
    CONF_TFT_UPLOAD_HTTP_BUFFER_SIZE_TX,
    CONF_TFT_UPLOAD_HTTP_RETRIES,
    CONF_TFT_UPLOAD_HTTP_TIMEOUT,
    CONF_TFT_UPLOAD_WATCHDOG_TIMEOUT,
    CONF_TFT_URL,
    CONF_TOUCH_SLEEP_TIMEOUT,
    CONF_WAKE_UP_PAGE,
)

CODEOWNERS = ["@senexcrenshaw", "@edwardtfn"]
DEPENDENCIES = ["uart"]


@dataclass
class NextionData:
    # A display with command_spacing is on the software UART of an ESP8266
    rx_quiet_wait: bool = False


_get_data = core_data_accessor(DOMAIN, NextionData)


def AUTO_LOAD() -> list[str]:
    base = ["binary_sensor", "switch", "sensor", "text_sensor"]
    if CORE.is_esp32:
        base.append("watchdog")
    return base


def _validate_tft_upload(config):
    for key in (CONF_TFT_UPLOAD_WATCHDOG_TIMEOUT, CONF_TFT_UPLOAD_HTTP_BUFFER_SIZE_TX):
        if key in config and not CORE.is_esp32:
            raise cv.Invalid(f"{key} is only available on ESP32")
    return config


CONFIG_SCHEMA = cv.All(
    display.BASIC_DISPLAY_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(Nextion),
            cv.Optional(CONF_AUTO_WAKE_ON_TOUCH, default=True): cv.boolean,
            cv.Optional(CONF_BRIGHTNESS): cv.percentage,
            cv.Optional(CONF_COMMAND_SPACING): cv.time_period_range(
                cv.positive_time_period_milliseconds, max="255ms"
            ),
            # Removed in 2026.11.0 - kept to provide helpful error message
            # Remove before 2027.5.0
            cv.Optional(CONF_DUMP_DEVICE_INFO): cv.invalid(
                "The 'dump_device_info' option has been removed in ESPHome 2026.11.0.\n"
                "Device info is now always logged, so remove this option from your configuration."
            ),
            cv.Optional(CONF_EXIT_REPARSE_ON_START, default=False): cv.boolean,
            cv.Optional(CONF_MAX_QUEUE_AGE, default="8000ms"): cv.uint16_milliseconds(),
            cv.Optional(CONF_MAX_COMMANDS_PER_LOOP): cv.uint16_t,
            cv.Optional(CONF_MAX_QUEUE_SIZE): cv.positive_int,
            cv.Optional(CONF_ON_BUFFER_OVERFLOW): automation.validate_automation({}),
            cv.Optional(CONF_ON_CUSTOM_BINARY_SENSOR): automation.validate_automation(
                {}
            ),
            cv.Optional(CONF_ON_CUSTOM_SENSOR): automation.validate_automation({}),
            cv.Optional(CONF_ON_CUSTOM_SWITCH): automation.validate_automation({}),
            cv.Optional(CONF_ON_CUSTOM_TEXT_SENSOR): automation.validate_automation({}),
            cv.Optional(CONF_ON_PAGE): automation.validate_automation({}),
            cv.Optional(CONF_ON_SETUP): automation.validate_automation({}),
            cv.Optional(CONF_ON_SLEEP): automation.validate_automation({}),
            cv.Optional(CONF_ON_TOUCH): automation.validate_automation({}),
            cv.Optional(CONF_ON_WAKE): automation.validate_automation({}),
            cv.Optional(CONF_SKIP_CONNECTION_HANDSHAKE, default=False): cv.boolean,
            cv.Optional(
                CONF_STARTUP_OVERRIDE_MS, default="8000ms"
            ): cv.uint16_milliseconds(),
            cv.Optional(CONF_START_UP_PAGE): cv.uint8_t,
            cv.Optional(CONF_TFT_UPLOAD_HTTP_BUFFER_SIZE_TX): cv.int_range(
                min=512, max=8192
            ),
            cv.Optional(CONF_TFT_UPLOAD_HTTP_RETRIES): cv.int_range(min=1, max=255),
            cv.Optional(CONF_TFT_UPLOAD_HTTP_TIMEOUT): cv.uint16_milliseconds(),
            cv.Optional(
                CONF_TFT_UPLOAD_WATCHDOG_TIMEOUT
            ): cv.positive_time_period_milliseconds,
            # TFT upload needs an HTTP client and runtime UART reconfiguration,
            # neither of which is implemented for the RP2 or host platforms.
            cv.Optional(CONF_TFT_URL): cv.All(
                cv.url,
                cv.only_on(
                    [
                        PLATFORM_ESP32,
                        PLATFORM_ESP8266,
                    ]
                ),
            ),
            cv.Optional(CONF_TOUCH_SLEEP_TIMEOUT): cv.Any(
                0, cv.int_range(min=3, max=65535)
            ),
            cv.Optional(CONF_WAKE_UP_PAGE): cv.uint8_t,
        }
    )
    .extend(cv.polling_component_schema("5s"))
    .extend(uart.UART_DEVICE_SCHEMA),
    cv.key_requires(
        (
            CONF_TFT_UPLOAD_HTTP_TIMEOUT,
            CONF_TFT_UPLOAD_HTTP_RETRIES,
            CONF_TFT_UPLOAD_HTTP_BUFFER_SIZE_TX,
            CONF_TFT_UPLOAD_WATCHDOG_TIMEOUT,
        ),
        CONF_TFT_URL,
    ),
    _validate_tft_upload,
)


def _final_validate(config: ConfigType) -> None:
    if CORE.is_esp32:
        esp32.validate_task_wdt_enabled(config, CONF_TFT_UPLOAD_WATCHDOG_TIMEOUT)
    # A software UART cannot receive while it sends, so a command there waits for a quiet line
    if (
        CORE.is_esp8266
        and CONF_COMMAND_SPACING in config
        and uart.esp8266_uses_software_serial(
            fv.get_declaring_config(config[CONF_UART_ID])
        )
    ):
        _get_data().rx_quiet_wait = True


FINAL_VALIDATE_SCHEMA = _final_validate


automation.register_apply_action(
    "display.nextion.set_brightness",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(Nextion),
            cv.Required(CONF_BRIGHTNESS): cv.templatable(cv.percentage),
        },
        key=CONF_BRIGHTNESS,
    ),
    automation.ApplyField(CONF_BRIGHTNESS, "set_brightness", cg.float_),
    automation.ApplyField(CONF_BRIGHTNESS, "set_backlight_brightness", cg.float_),
)


_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(CONF_ON_SETUP, "add_setup_state_callback"),
    automation.CallbackAutomation(CONF_ON_SLEEP, "add_sleep_state_callback"),
    automation.CallbackAutomation(CONF_ON_WAKE, "add_wake_state_callback"),
    automation.CallbackAutomation(
        CONF_ON_PAGE, "add_new_page_callback", [(cg.uint8, "x")]
    ),
    automation.CallbackAutomation(
        CONF_ON_TOUCH,
        "add_touch_event_callback",
        [
            (cg.uint8, "page_id"),
            (cg.uint8, "component_id"),
            (cg.bool_, "touch_event"),
        ],
    ),
    automation.CallbackAutomation(
        CONF_ON_BUFFER_OVERFLOW, "add_buffer_overflow_event_callback"
    ),
)

# The strings live only while the callback runs
_CUSTOM_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(
        CONF_ON_CUSTOM_BINARY_SENSOR,
        "add_custom_binary_sensor_callback",
        [(cg.StringRef, "key"), (cg.bool_, "value")],
    ),
    automation.CallbackAutomation(
        CONF_ON_CUSTOM_SENSOR,
        "add_custom_sensor_callback",
        [(cg.StringRef, "key"), (cg.int32, "value")],
    ),
    automation.CallbackAutomation(
        CONF_ON_CUSTOM_SWITCH,
        "add_custom_switch_callback",
        [(cg.StringRef, "key"), (cg.bool_, "value")],
    ),
    automation.CallbackAutomation(
        CONF_ON_CUSTOM_TEXT_SENSOR,
        "add_custom_text_sensor_callback",
        [(cg.StringRef, "key"), (cg.StringRef, "value")],
    ),
)

# Map custom trigger config keys to their conditional defines
_CUSTOM_TRIGGER_DEFINES = {
    CONF_ON_CUSTOM_BINARY_SENSOR: "USE_NEXTION_TRIGGER_CUSTOM_BINARY_SENSOR",
    CONF_ON_CUSTOM_SENSOR: "USE_NEXTION_TRIGGER_CUSTOM_SENSOR",
    CONF_ON_CUSTOM_SWITCH: "USE_NEXTION_TRIGGER_CUSTOM_SWITCH",
    CONF_ON_CUSTOM_TEXT_SENSOR: "USE_NEXTION_TRIGGER_CUSTOM_TEXT_SENSOR",
}


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await uart.register_uart_device(var, config)

    cg.add(var.set_max_queue_age(config[CONF_MAX_QUEUE_AGE]))

    if max_queue_size := config.get(CONF_MAX_QUEUE_SIZE):
        cg.add_define("USE_NEXTION_MAX_QUEUE_SIZE")
        cg.add(var.set_max_queue_size(max_queue_size))

    if command_spacing := config.get(CONF_COMMAND_SPACING):
        cg.add_define("USE_NEXTION_COMMAND_SPACING")
        cg.add(var.set_command_spacing(command_spacing.total_milliseconds))
        if _get_data().rx_quiet_wait:
            cg.add_define("USE_NEXTION_RX_QUIET_WAIT")

    cg.add(var.set_startup_override_ms(config[CONF_STARTUP_OVERRIDE_MS]))

    cg.add_optional(var.set_brightness, config.get(CONF_BRIGHTNESS))

    await display.add_writer(var, config, nextion_ref)

    if (tft_url := config.get(CONF_TFT_URL)) is not None:
        cg.add_define("USE_NEXTION_TFT_UPLOAD")
        cg.add(var.set_tft_url(tft_url))

        # TFT upload HTTP timeout (default: 4.5s)
        if (http_timeout := config.get(CONF_TFT_UPLOAD_HTTP_TIMEOUT)) is not None:
            cg.add(var.set_tft_upload_http_timeout(http_timeout.total_milliseconds))

        # TFT upload HTTP TX buffer size (ESP32 only; unset = ESP-IDF default)
        cg.add_optional(
            var.set_tft_upload_http_buffer_size_tx,
            config.get(CONF_TFT_UPLOAD_HTTP_BUFFER_SIZE_TX),
        )

        # TFT upload HTTP retries (default: 5)
        cg.add_optional(
            var.set_tft_upload_http_retries, config.get(CONF_TFT_UPLOAD_HTTP_RETRIES)
        )

        # TFT upload watchdog timeout (default: 0 = no adjustment)
        if (
            watchdog_timeout := config.get(CONF_TFT_UPLOAD_WATCHDOG_TIMEOUT)
        ) is not None:
            cg.add(
                var.set_tft_upload_watchdog_timeout(watchdog_timeout.total_milliseconds)
            )

        if CORE.is_esp32:
            esp32.request_http_client()
            esp32.allow_insecure_tls()
        elif CORE.is_esp8266:
            cg.add_library("ESP8266HTTPClient", None)

    cg.add_optional(var.set_touch_sleep_timeout, config.get(CONF_TOUCH_SLEEP_TIMEOUT))

    cg.add_optional(var.set_wake_up_page, config.get(CONF_WAKE_UP_PAGE))

    if (start_up_page := config.get(CONF_START_UP_PAGE)) is not None:
        cg.add_define("USE_NEXTION_CONF_START_UP_PAGE")
        cg.add(var.set_start_up_page(start_up_page))

    cg.add(var.set_auto_wake_on_touch(config[CONF_AUTO_WAKE_ON_TOUCH]))

    if config[CONF_EXIT_REPARSE_ON_START]:
        cg.add_define("USE_NEXTION_CONFIG_EXIT_REPARSE_ON_START")

    if config[CONF_SKIP_CONNECTION_HANDSHAKE]:
        cg.add_define("USE_NEXTION_CONFIG_SKIP_CONNECTION_HANDSHAKE")

    if max_commands_per_loop := config.get(CONF_MAX_COMMANDS_PER_LOOP):
        cg.add_define("USE_NEXTION_MAX_COMMANDS_PER_LOOP")
        cg.add(var.set_max_commands_per_loop(max_commands_per_loop))

    await display.register_display(var, config)
    for conf_key, define_name in _CUSTOM_TRIGGER_DEFINES.items():
        if config.get(conf_key):
            cg.add_define(define_name)

    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)
    for entry in _CUSTOM_CALLBACK_AUTOMATIONS:
        for conf in config.get(entry.conf_key, []):
            await automation.build_callback_automation(
                var,
                entry.callback_method,
                automation.owning_args(entry.args, conf),
                conf,
            )

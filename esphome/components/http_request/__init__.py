from dataclasses import dataclass
from pathlib import Path
from typing import Any

from esphome import automation
import esphome.codegen as cg
from esphome.components import esp32
from esphome.components.const import (
    CONF_CA_CERTIFICATE_PATH,
    CONF_REQUEST_HEADERS,
    CONF_VERIFY_SSL,
)
from esphome.config_helpers import filter_source_files_from_platform
import esphome.config_validation as cv
from esphome.const import (
    CONF_CAPTURE_RESPONSE,
    CONF_ESP8266_DISABLE_SSL_SUPPORT,
    CONF_ID,
    CONF_METHOD,
    CONF_ON_ERROR,
    CONF_ON_RESPONSE,
    CONF_TIMEOUT,
    CONF_URL,
    CONF_WATCHDOG_TIMEOUT,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_HOST,
    PLATFORM_LN882X,
    PLATFORM_RP2,
    PLATFORM_RTL87XX,
    PlatformFramework,
    __version__,
)
from esphome.core import CORE, ID, Lambda, TimePeriodMilliseconds
from esphome.cpp_generator import MockObj, TemplateArgsType
import esphome.final_validate as fv
from esphome.helpers import IS_MACOS
from esphome.types import ConfigType

DEPENDENCIES = ["network"]
AUTO_LOAD = ["json", "watchdog"]
DOMAIN = "http_request"

http_request_ns = cg.esphome_ns.namespace("http_request")
HttpRequestComponent = http_request_ns.class_("HttpRequestComponent", cg.Component)
HttpRequestArduino = http_request_ns.class_("HttpRequestArduino", HttpRequestComponent)
HttpRequestIDF = http_request_ns.class_("HttpRequestIDF", HttpRequestComponent)
HttpRequestHost = http_request_ns.class_("HttpRequestHost", HttpRequestComponent)

HttpContainer = http_request_ns.class_("HttpContainer")
RequestHeader = http_request_ns.struct("RequestHeader")

HttpRequestSendAction = http_request_ns.class_(
    "HttpRequestSendAction", automation.Action
)

CONF_HTTP_REQUEST_ID = "http_request_id"

CONF_USERAGENT = "useragent"
CONF_FOLLOW_REDIRECTS = "follow_redirects"
CONF_REDIRECT_LIMIT = "redirect_limit"
CONF_MAX_CONCURRENT_REQUESTS = "max_concurrent_requests"
CONF_BUFFER_SIZE_RX = "buffer_size_rx"
CONF_BUFFER_SIZE_TX = "buffer_size_tx"
CONF_TLS_BUFFER_SIZE_RX = "tls_buffer_size_rx"
CONF_TLS_BUFFER_SIZE_TX = "tls_buffer_size_tx"

CONF_MAX_RESPONSE_BUFFER_SIZE = "max_response_buffer_size"
CONF_HEADERS = "headers"
CONF_COLLECT_HEADERS = "collect_headers"
CONF_BODY = "body"
CONF_JSON = "json"


@dataclass(frozen=True)
class HttpRequestSettings:
    """Settings of the http_request component, as http_request_settings() returns them."""

    # None on platforms without a buffer_size_tx option
    buffer_size_tx: int | None
    follow_redirects: bool
    redirect_limit: int


def http_request_settings() -> HttpRequestSettings | None:
    """Return the settings of the http_request component, for final validation.

    None without an http_request component.
    """
    if (config := fv.full_config.get().get(DOMAIN)) is None:
        return None
    return HttpRequestSettings(
        buffer_size_tx=config.get(CONF_BUFFER_SIZE_TX),
        follow_redirects=config[CONF_FOLLOW_REDIRECTS],
        redirect_limit=config[CONF_REDIRECT_LIMIT],
    )


def custom_ca_configured() -> bool:
    """True when HTTPS requests trust only a configured CA certificate."""
    config = CORE.config.get(DOMAIN) or {}
    return bool(config.get(CONF_VERIFY_SSL) and config.get(CONF_CA_CERTIFICATE_PATH))


def validate_url(value: Any) -> str:
    value = cv.url(value)
    if value.startswith(("http://", "https://")):
        return value
    raise cv.Invalid("URL must start with 'http://' or 'https://'")


def validate_ssl_verification(config: ConfigType) -> ConfigType:
    error_message = ""

    if CORE.is_rp2 and config[CONF_VERIFY_SSL]:
        error_message = "ESPHome does not support certificate verification on RP2040"

    if (
        CORE.is_esp8266
        and not config[CONF_ESP8266_DISABLE_SSL_SUPPORT]
        and config[CONF_VERIFY_SSL]
    ):
        error_message = "ESPHome does not support certificate verification on ESP8266"

    if len(error_message) > 0:
        raise cv.Invalid(
            f"{error_message}. Set '{CONF_VERIFY_SSL}: false' to skip certificate validation and allow less secure HTTPS connections."
        )

    return config


# esp_http_client_open() runs DNS, TCP connect and the TLS handshake with no
# watchdog feed in between; each can take up to `timeout` on ESP-IDF.
WATCHDOG_TIMEOUT_MULTIPLIER = 3
# Headroom over the exact worst case so a fully stalled open does not land on
# the watchdog deadline.
WATCHDOG_TIMEOUT_MARGIN_MS = 1000
# The size is stored in 31 bits, and the buffer gets one more byte for the NUL terminator
MAX_RESPONSE_BUFFER_SIZE = 2**31 - 1

# libretiny::WDT_TIMEOUT_MS, the hardware watchdog arch_init() arms
LIBRETINY_WDT_TIMEOUT_MS = 10000
# libretiny::WDT_MAX_MS, the longest watchdog period BK72xx and LN882x can hold
LIBRETINY_WDT_MAX_MS = 0xFFFF
# LibreTiny resolves the host name before the connect timeout applies, blocking
# until lwIP gives up: 7s of retries for each of its 2 DNS servers, plus a timer tick
LIBRETINY_DNS_WORST_CASE_MS = 15000
# A request body that keeps moving may send this long beyond `timeout` before
# DeadlineWiFiClient stops it (SEND_CAP_EXTRA_MS in http_request_arduino.cpp)
LIBRETINY_WRITE_WORST_CASE_MS = 10000
# Time a LibreTiny request can block beyond 3 x timeout
LIBRETINY_EXTRA_MS = LIBRETINY_DNS_WORST_CASE_MS + LIBRETINY_WRITE_WORST_CASE_MS
# The longest timeout whose derived watchdog still fits in that period
LIBRETINY_MAX_TIMEOUT_MS = (
    LIBRETINY_WDT_MAX_MS - WATCHDOG_TIMEOUT_MARGIN_MS - LIBRETINY_EXTRA_MS
) // WATCHDOG_TIMEOUT_MULTIPLIER


def _check_watchdog_covers(value: TimePeriodMilliseconds) -> TimePeriodMilliseconds:
    """Refuse a timeout on BK72xx and LN882x that the watchdog could not cover."""
    if (
        CORE.is_bk72xx or CORE.is_ln882x
    ) and value.total_milliseconds > LIBRETINY_MAX_TIMEOUT_MS:
        raise cv.Invalid(
            f"Must be at most {LIBRETINY_MAX_TIMEOUT_MS}ms on {CORE.target_platform}, "
            "the longest request its watchdog can cover with time for DNS and a stalled send"
        )
    return value


validate_timeout = cv.All(cv.positive_time_period_milliseconds, _check_watchdog_covers)


def default_watchdog_timeout(config: ConfigType) -> None:
    """Arm the request watchdog on ESP32 and LibreTiny when the user did not set it.

    The default never goes below the platform watchdog, so a user who
    widened `esp32.watchdog_timeout` or overrode it in sdkconfig_options keeps
    that window during requests.
    When the ESP32 task watchdog is disabled, the request watchdog cannot be set.
    On BK72xx and LN882x `validate_timeout` keeps it within the longest period
    they can hold.
    """
    extra_ms = 0
    if CORE.is_libretiny:
        platform_ms = LIBRETINY_WDT_TIMEOUT_MS
        extra_ms = LIBRETINY_EXTRA_MS
    elif CORE.is_esp32:
        esp32.validate_task_wdt_enabled(config, CONF_WATCHDOG_TIMEOUT)
        platform_ms = esp32.effective_task_wdt_timeout_ms()
    else:
        return
    max_ms = LIBRETINY_WDT_MAX_MS if CORE.is_bk72xx or CORE.is_ln882x else None
    if (explicit := config.get(CONF_WATCHDOG_TIMEOUT)) is not None:
        if max_ms is not None and explicit.total_milliseconds > max_ms:
            raise cv.Invalid(
                f"Must be at most {max_ms}ms on {CORE.target_platform}",
                path=[CONF_WATCHDOG_TIMEOUT],
            )
        return
    if platform_ms == 0:
        return
    derived_ms = max(
        config[CONF_TIMEOUT].total_milliseconds * WATCHDOG_TIMEOUT_MULTIPLIER
        + WATCHDOG_TIMEOUT_MARGIN_MS
        + extra_ms,
        platform_ms,
    )
    config[CONF_WATCHDOG_TIMEOUT] = TimePeriodMilliseconds(milliseconds=derived_ms)


def _declare_request_class(value: Any) -> ID:
    if CORE.is_host:
        return cv.declare_id(HttpRequestHost)(value)
    if CORE.is_esp32:
        return cv.declare_id(HttpRequestIDF)(value)
    if CORE.is_esp8266 or CORE.is_rp2 or CORE.is_libretiny:
        return cv.declare_id(HttpRequestArduino)(value)
    return NotImplementedError


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): _declare_request_class,
            cv.Optional(
                CONF_USERAGENT, f"ESPHome/{__version__} (https://esphome.io)"
            ): cv.string,
            cv.Optional(CONF_FOLLOW_REDIRECTS, True): cv.boolean,
            cv.Optional(CONF_REDIRECT_LIMIT, 3): cv.int_,
            # Each request holds a client, and a TLS client about 40 kB
            cv.Optional(CONF_MAX_CONCURRENT_REQUESTS, default=1): cv.int_range(
                min=1, max=4
            ),
            cv.Optional(CONF_TIMEOUT, default="4.5s"): validate_timeout,
            cv.SplitDefault(CONF_ESP8266_DISABLE_SSL_SUPPORT, esp8266=False): cv.All(
                cv.only_on_esp8266, cv.boolean
            ),
            cv.Optional(CONF_VERIFY_SSL, default=True): cv.boolean,
            cv.Optional(CONF_WATCHDOG_TIMEOUT): cv.All(
                cv.only_on(
                    [
                        PLATFORM_ESP32,
                        PLATFORM_RP2,
                        PLATFORM_BK72XX,
                        PLATFORM_LN882X,
                        PLATFORM_RTL87XX,
                    ]
                ),
                cv.positive_not_null_time_period,
                cv.positive_time_period_milliseconds,
            ),
            cv.SplitDefault(CONF_BUFFER_SIZE_RX, esp32=512): cv.All(
                cv.uint16_t, cv.only_on_esp32
            ),
            cv.SplitDefault(CONF_BUFFER_SIZE_TX, esp32=512): cv.All(
                cv.uint16_t, cv.only_on_esp32
            ),
            cv.SplitDefault(CONF_TLS_BUFFER_SIZE_RX, esp8266=512): cv.All(
                cv.uint16_t, cv.only_on_esp8266
            ),
            cv.SplitDefault(CONF_TLS_BUFFER_SIZE_TX, esp8266=512): cv.All(
                cv.uint16_t, cv.only_on_esp8266
            ),
            cv.Optional(CONF_CA_CERTIFICATE_PATH): cv.All(
                cv.file_,
                cv.Any(cv.only_on(PLATFORM_HOST), cv.only_on_esp32),
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.require_framework_version(
        esp8266_arduino=cv.Version(0, 0, 0),
        esp32_arduino=cv.Version(0, 0, 0),
        esp_idf=cv.Version(0, 0, 0),
        rp2_arduino=cv.Version(0, 0, 0),
        rtl87xx_arduino=cv.Version(0, 0, 0),
        ln882x_arduino=cv.Version(0, 0, 0),
        bk72xx_arduino=cv.Version(0, 0, 0),
        host=cv.Version(0, 0, 0),
    ),
    validate_ssl_verification,
)

FINAL_VALIDATE_SCHEMA = default_watchdog_timeout


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    cg.add(var.set_timeout(config[CONF_TIMEOUT]))
    cg.add(var.set_useragent(config[CONF_USERAGENT]))
    cg.add(var.set_follow_redirects(config[CONF_FOLLOW_REDIRECTS]))
    cg.add(var.set_redirect_limit(config[CONF_REDIRECT_LIMIT]))
    if (max_concurrent := config[CONF_MAX_CONCURRENT_REQUESTS]) != 1:
        cg.add(var.set_max_concurrent_requests(max_concurrent))

    if CORE.is_esp8266 and not config[CONF_ESP8266_DISABLE_SSL_SUPPORT]:
        cg.add_define("USE_HTTP_REQUEST_ESP8266_HTTPS")
        cg.add(var.set_tls_buffer_size_rx(config[CONF_TLS_BUFFER_SIZE_RX]))
        cg.add(var.set_tls_buffer_size_tx(config[CONF_TLS_BUFFER_SIZE_TX]))

    if CORE.is_bk72xx or CORE.is_ln882x:
        # perform() caps a timeout from a lambda, which the config check cannot see
        cg.add_define("USE_HTTP_REQUEST_MAX_TIMEOUT_MS", LIBRETINY_MAX_TIMEOUT_MS)

    if timeout_ms := config.get(CONF_WATCHDOG_TIMEOUT):
        cg.add(var.set_watchdog_timeout(timeout_ms))

    if CORE.is_esp32:
        esp32.request_http_client()

        cg.add(var.set_buffer_size_rx(config[CONF_BUFFER_SIZE_RX]))
        cg.add(var.set_buffer_size_tx(config[CONF_BUFFER_SIZE_TX]))
        cg.add(var.set_verify_ssl(config[CONF_VERIFY_SSL]))

        if config.get(CONF_VERIFY_SSL):
            if ca_cert_path := config.get(CONF_CA_CERTIFICATE_PATH):
                with Path(ca_cert_path).open(encoding="utf-8") as f:
                    ca_cert_content = f.read()
                cg.add(var.set_ca_certificate(ca_cert_content))
            else:
                # Uses the certificate bundle configured in esp32 component.
                # By default, ESPHome uses the CMN (common CAs) bundle which covers
                # ~99% of websites including GitHub, Let's Encrypt, DigiCert, etc.
                # If connecting to services with uncommon CAs, components can call:
                #   esp32.require_full_certificate_bundle()
                # Or users can set in their config:
                #   esp32:
                #     framework:
                #       advanced:
                #         use_full_certificate_bundle: true
                esp32.require_certificate_bundle()

        else:
            esp32.allow_insecure_tls()
    if CORE.is_esp8266:
        cg.add_library("ESP8266HTTPClient", None)
    if CORE.is_rp2 and CORE.using_arduino:
        cg.add_library("HTTPClient", None)
    if CORE.is_host:
        if IS_MACOS:
            cg.add_build_flag("-I/opt/homebrew/opt/openssl/include")
            cg.add_build_flag("-L/opt/homebrew/opt/openssl/lib")
            cg.add_build_flag("-lssl")
            cg.add_build_flag("-lcrypto")
            cg.add_build_flag("-Wl,-framework,CoreFoundation")
            cg.add_build_flag("-Wl,-framework,Security")
            cg.add_define("CPPHTTPLIB_USE_CERTS_FROM_MACOSX_KEYCHAIN")
            cg.add_define("CPPHTTPLIB_OPENSSL_SUPPORT")
        elif path := config.get(CONF_CA_CERTIFICATE_PATH):
            cg.add_define("CPPHTTPLIB_OPENSSL_SUPPORT")
            cg.add(var.set_ca_path(str(path)))
            cg.add_build_flag("-lssl")
            cg.add_build_flag("-lcrypto")

    await cg.register_component(var, config)


HTTP_REQUEST_ACTION_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(HttpRequestComponent),
        cv.Required(CONF_URL): cv.templatable(validate_url),
        cv.Optional(CONF_HEADERS): cv.invalid(
            "The 'headers' options has been renamed to 'request_headers'"
        ),
        cv.Optional(CONF_REQUEST_HEADERS): cv.All(
            cv.Schema({cv.string: cv.templatable(cv.string)})
        ),
        cv.Optional(CONF_COLLECT_HEADERS): cv.ensure_list(cv.string),
        cv.Optional(CONF_VERIFY_SSL): cv.invalid(
            f"{CONF_VERIFY_SSL} has moved to the base component configuration."
        ),
        cv.Optional(CONF_CAPTURE_RESPONSE, default=False): cv.boolean,
        cv.Optional(CONF_ON_RESPONSE): automation.validate_automation(single=True),
        cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
        cv.Optional(CONF_MAX_RESPONSE_BUFFER_SIZE, default="1kB"): cv.All(
            cv.validate_bytes, cv.int_range(max=MAX_RESPONSE_BUFFER_SIZE)
        ),
        cv.Optional(CONF_TIMEOUT): cv.templatable(validate_timeout),
    }
)
HTTP_REQUEST_GET_ACTION_SCHEMA = automation.maybe_conf(
    CONF_URL,
    HTTP_REQUEST_ACTION_SCHEMA.extend(
        {
            cv.Optional(CONF_METHOD, default="GET"): cv.one_of("GET", upper=True),
        }
    ),
)
HTTP_REQUEST_POST_ACTION_SCHEMA = automation.maybe_conf(
    CONF_URL,
    HTTP_REQUEST_ACTION_SCHEMA.extend(
        {
            cv.Optional(CONF_METHOD, default="POST"): cv.one_of("POST", upper=True),
            cv.Exclusive(CONF_BODY, "body"): cv.templatable(cv.string),
            cv.Exclusive(CONF_JSON, "body"): cv.Any(
                cv.lambda_,
                cv.All(cv.Schema({cv.string: cv.templatable(cv.string_strict)})),
            ),
        }
    ),
)
HTTP_REQUEST_SEND_ACTION_SCHEMA = HTTP_REQUEST_ACTION_SCHEMA.extend(
    {
        cv.Required(CONF_METHOD): cv.one_of(
            "GET", "POST", "PUT", "DELETE", "PATCH", upper=True
        ),
        cv.Exclusive(CONF_BODY, "body"): cv.templatable(cv.string),
        cv.Exclusive(CONF_JSON, "body"): cv.Any(
            cv.lambda_,
            cv.All(cv.Schema({cv.string: cv.templatable(cv.string_strict)})),
        ),
    }
)


@automation.register_action(
    "http_request.get",
    HttpRequestSendAction,
    HTTP_REQUEST_GET_ACTION_SCHEMA,
    synchronous=False,
)
@automation.register_action(
    "http_request.post",
    HttpRequestSendAction,
    HTTP_REQUEST_POST_ACTION_SCHEMA,
    synchronous=False,
)
@automation.register_action(
    "http_request.send",
    HttpRequestSendAction,
    HTTP_REQUEST_SEND_ACTION_SCHEMA,
    synchronous=False,
)
async def http_request_action_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    paren = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, paren)

    template_ = await cg.templatable(config[CONF_URL], args, cg.std_string)
    cg.add(var.set_url(template_))
    template_ = await cg.templatable(config[CONF_METHOD], args, cg.const_char_ptr)
    cg.add(var.set_method(template_))

    capture_response = config[CONF_CAPTURE_RESPONSE]
    if capture_response:
        template_ = await cg.templatable(capture_response, args, cg.bool_)
        cg.add(var.set_capture_response(template_))
        cg.add_define("USE_HTTP_REQUEST_RESPONSE")

    cg.add(var.set_max_response_buffer_size(config[CONF_MAX_RESPONSE_BUFFER_SIZE]))

    if CONF_TIMEOUT in config:
        template_ = await cg.templatable(config[CONF_TIMEOUT], args, cg.uint32)
        cg.add(var.set_timeout(template_))

    if CONF_BODY in config:
        template_ = await cg.templatable(config[CONF_BODY], args, cg.std_string)
        cg.add(var.set_body(template_))
    if CONF_JSON in config:
        json_ = config[CONF_JSON]
        if isinstance(json_, Lambda):
            args_ = args + [(cg.JsonObject, "root")]
            lambda_ = await cg.process_lambda(json_, args_, return_type=cg.void)
            cg.add(var.set_json(lambda_))
        else:
            entry = action_id.type.template(template_arg).class_("JsonEntry")
            storage = cg.static_storage(action_id, entry, len(json_))
            cg.add(var.set_json_storage(storage))
            for key in json_:
                template_ = await cg.templatable(json_[key], args, cg.std_string)
                cg.add(var.add_json(key, template_))
    if request_headers := config.get(CONF_REQUEST_HEADERS):
        # A user lambda may keep static state, so only all-constant lists are shared
        share = not any(map(cg.is_template, request_headers.values()))
        # Constant headers ignore their arguments, so drop the names: identical lists
        # from scripts with different parameter names then render the same table.
        header_args = [(arg_type, "") for arg_type, _ in args] if share else args
        headers = [
            cg.StructInitializer(
                "",
                ("name", key),
                ("value", await cg.templatable(value, header_args, cg.const_char_ptr)),
            )
            for key, value in request_headers.items()
        ]
        table = cg.shared_progmem_array(
            "http_request_headers",
            RequestHeader.template(*[arg_type for arg_type, _ in args]),
            headers,
            share=share,
        )
        cg.add(var.set_request_headers(table, len(headers)))

    for value in config.get(CONF_COLLECT_HEADERS, []):
        cg.add(var.add_collect_header(value.lower()))

    response = (cg.std_shared_ptr.template(HttpContainer), "response")
    if (response_conf := config.get(CONF_ON_RESPONSE)) is not None:
        if capture_response and automation.has_non_synchronous_actions(response_conf):
            # An automation that defers keeps its own copy of the body, so it gets a std::string made after
            # the receive buffer is freed, not a view into the buffer it would copy while both are alive
            cg.add_define("USE_HTTP_REQUEST_RESPONSE_COPY")
            response_args = [response, (cg.std_string_ref, "body"), *args]
            setter = var.set_on_response_with_body_copy
        elif capture_response:
            # The body slot is compiled with USE_HTTP_REQUEST_RESPONSE, set above
            response_args = [response, (cg.StringRef.const_ref(), "body"), *args]
            setter = var.set_on_response_with_body
        else:
            cg.add_define("USE_HTTP_REQUEST_ON_RESPONSE")
            response_args = [response, *args]
            setter = var.set_on_response
        callback = await automation.build_trigger_callback(
            response_args, response_conf, params=response_args
        )
        cg.add(setter(callback))

    if (error_conf := config.get(CONF_ON_ERROR)) is not None:
        cg.add_define("USE_HTTP_REQUEST_ON_ERROR")
        callback = await automation.build_trigger_callback(
            args, error_conf, params=args
        )
        cg.add(var.set_on_error(callback))

    return var


FILTER_SOURCE_FILES = filter_source_files_from_platform(
    {
        "http_request_host.cpp": {PlatformFramework.HOST_NATIVE},
        "http_request_arduino.cpp": {
            PlatformFramework.ESP8266_ARDUINO,
            PlatformFramework.RP2_ARDUINO,
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
        "http_request_idf.cpp": {
            PlatformFramework.ESP32_ARDUINO,
            PlatformFramework.ESP32_IDF,
        },
    }
)

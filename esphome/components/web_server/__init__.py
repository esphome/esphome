from __future__ import annotations

import base64
from dataclasses import dataclass, field
import gzip
import logging
from pathlib import Path
import re
from typing import Any, Literal

import esphome.codegen as cg
from esphome.components import web_server_base, web_server_idf
from esphome.components.json import enable_arena
from esphome.components.logger import request_log_listener
from esphome.components.web_server_base import (
    CONF_WEB_SERVER_BASE_ID,
    MAX_ORIGIN_LENGTH,
)
import esphome.config_validation as cv

# Re-exported so entity components and external components keep importing
# these from web_server; defined outside this package so entity base
# schemas do not need to import it.
from esphome.const import (  # noqa: F401
    CONF_AP,
    CONF_AUTH,
    CONF_COMPRESSION,
    CONF_CSS_INCLUDE,
    CONF_CSS_URL,
    CONF_ENABLE_PRIVATE_NETWORK_ACCESS,
    CONF_ID,
    CONF_INCLUDE_INTERNAL,
    CONF_JS_INCLUDE,
    CONF_JS_URL,
    CONF_LOCAL,
    CONF_LOG,
    CONF_MANUAL_IP,
    CONF_NAME,
    CONF_NETWORKS,
    CONF_OTA,
    CONF_PASSWORD,
    CONF_PORT,
    CONF_SORTING_GROUP_ID,
    CONF_SORTING_WEIGHT,
    CONF_STATIC_IP,
    CONF_TYPE,
    CONF_USERNAME,
    CONF_VERSION,
    CONF_WEB_SERVER,
    CONF_WIFI,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_LN882X,
    PLATFORM_RP2,
    PLATFORM_RTL87XX,
)
from esphome.core import (
    CORE,
    ID,
    CoroPriority,
    EsphomeError,
    core_data_accessor,
    coroutine_with_priority,
)
from esphome.core.entity_helpers import WEBSERVER_SORTING_SCHEMA  # noqa: F401
from esphome.cpp_generator import MockObj, UnaryOpExpression
import esphome.final_validate as fv
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)


def AUTO_LOAD() -> list[str]:
    # No config parameter: a dynamic auto-load would satisfy ota.web_server's dependency too late
    auto_load = ["json", "web_server_base"]
    # The AP mode DNS server needs socket; CORE.raw_config already has a wifi block from a package
    wifi = CORE.raw_config.get(CONF_WIFI) if CORE.raw_config else None
    if (
        CORE.is_esp32
        and wifi is not None
        and (not isinstance(wifi, dict) or CONF_AP in wifi)
    ):
        auto_load.append("socket")
    return auto_load


DOMAIN = "web_server"

AUTH_TYPE_BASIC = "basic"
AUTH_TYPE_DIGEST = "digest"

CONF_SORTING_GROUPS = "sorting_groups"
CONF_ALLOWED_ORIGINS = "allowed_origins"

# Schema default that also matches the C++ initializer in web_server_base.h; codegen
# skips the setter when the config equals it.
DEFAULT_PORT = 80


web_server_ns = cg.esphome_ns.namespace("web_server")
WebServer = web_server_ns.class_("WebServer", cg.Component)
ProgmemStringRef = cg.esphome_ns.class_("ProgmemStringRef")

DEFAULT_SORTING_WEIGHT = 50.0


@dataclass
class SortingEntry:
    address: cg.RawExpression
    group_id: ID | None
    weight: float


@dataclass
class WebServerData:
    sorting_entities: list[SortingEntry] = field(default_factory=list)
    emitted: bool = False


_get_data = core_data_accessor(DOMAIN, WebServerData)


# (css_url, js_url) filled in for each version when the config leaves them out.
DEFAULT_URLS = {
    1: (
        "https://oi.esphome.io/v1/webserver-v1.min.css",
        "https://oi.esphome.io/v1/webserver-v1.min.js",
    ),
    2: ("", "https://oi.esphome.io/v2/www.js"),
    3: ("", "https://oi.esphome.io/v3/www.js"),
}


def default_url(config: ConfigType) -> ConfigType:
    config = config.copy()
    css_url, js_url = DEFAULT_URLS[config[CONF_VERSION]]
    config.setdefault(CONF_CSS_URL, css_url)
    config.setdefault(CONF_JS_URL, js_url)
    return config


def validate_version_deprecated(config: ConfigType) -> ConfigType:
    if config[CONF_VERSION] == 1:
        _LOGGER.warning(
            "Version 1 of 'web_server' is deprecated and will be removed in "
            "2027.1.0. Please migrate to version 2 (the default) or version 3."
        )
    return config


def validate_auth_type_deprecated(auth: ConfigType) -> ConfigType:
    # Remove before 2027.1.0: the default auth scheme changes from basic to digest.
    if CONF_TYPE not in auth:
        _LOGGER.warning(
            "The 'web_server' 'auth' scheme currently defaults to 'basic', which sends the "
            "password over the network in an easily reversible form. The default will change "
            "to 'digest' in ESPHome 2027.1.0. To keep using basic authentication, set "
            "'type: basic' under 'auth:' explicitly; otherwise set 'type: digest' now to "
            "adopt the more secure scheme."
        )
    return auth


def validate_ota(config: ConfigType) -> ConfigType:
    # The OTA option only accepts False to explicitly disable OTA for web_server
    # IMPORTANT: Setting ota: false ONLY affects the web_server component
    # The captive_portal component will still be able to perform OTA updates
    if CONF_OTA in config and config[CONF_OTA] is not False:
        raise cv.Invalid(
            f"The '{CONF_OTA}' option in 'web_server' only accepts 'false' to disable OTA. "
            f"To enable OTA, please use the new OTA platform structure instead:\n\n"
            f"ota:\n"
            f"  - platform: web_server\n\n"
            f"See https://esphome.io/components/ota for more information."
        )
    return config


# An Origin header is always "scheme://host[:port]" with no path or trailing slash.
_ORIGIN_RE = re.compile(r"^[a-zA-Z][a-zA-Z0-9+.-]*://[^/\s]+$")


def validate_origin(value: Any) -> str:
    # "*" is the wildcard that allows any origin.
    if value == "*":
        return value
    value = cv.string_strict(value)
    if not _ORIGIN_RE.match(value):
        raise cv.Invalid(
            f"'{value}' is not a valid origin. An origin must be 'scheme://host[:port]' with no "
            f"path or trailing slash (e.g. 'https://example.com'), or '*' to allow any origin."
        )
    if len(value) > MAX_ORIGIN_LENGTH:
        raise cv.Invalid(
            f"'{value}' is too long; an allowed origin can have at most "
            f"{MAX_ORIGIN_LENGTH} characters."
        )
    # Browsers send the scheme and host lowercased in the Origin header, so normalize to match.
    return value.lower()


def validate_private_network_access(config: ConfigType) -> ConfigType:
    # PNA preflights are always cross-origin, so they can only be authorized against the
    # allowed_origins list. Enabling PNA without any origins would deny every PNA request.
    if (
        config[CONF_ENABLE_PRIVATE_NETWORK_ACCESS]
        and config.get(CONF_ALLOWED_ORIGINS) is None
    ):
        raise cv.Invalid(
            f"'{CONF_ALLOWED_ORIGINS}' must be set when "
            f"'{CONF_ENABLE_PRIVATE_NETWORK_ACCESS}' is enabled. List each origin that is "
            f"allowed to reach the device (e.g. 'https://example.com'). '*' allows any origin "
            f"but is not recommended.",
            path=[CONF_ENABLE_PRIVATE_NETWORK_ACCESS],
        )
    return config


def _validate_no_sorting_component(
    sorting_component: str,
    webserver_version: int,
    config: ConfigType,
    path: list[str] | None = None,
) -> None:
    if path is None:
        path = []
    if CONF_WEB_SERVER in config and sorting_component in config[CONF_WEB_SERVER]:
        raise cv.FinalExternalInvalid(
            f"{sorting_component} on entities is not supported in web_server version {webserver_version}",
            path=path + [sorting_component],
        )
    for p, value in config.items():
        if isinstance(value, dict):
            _validate_no_sorting_component(
                sorting_component, webserver_version, value, path + [p]
            )
        elif isinstance(value, list):
            for i, item in enumerate(value):
                if isinstance(item, dict):
                    _validate_no_sorting_component(
                        sorting_component, webserver_version, item, path + [p, i]
                    )


def _final_validate_sorting(config: ConfigType) -> None:
    if (webserver_version := config.get(CONF_VERSION)) != 3:
        _validate_no_sorting_component(
            CONF_SORTING_WEIGHT, webserver_version, fv.full_config.get()
        )
        _validate_no_sorting_component(
            CONF_SORTING_GROUP_ID, webserver_version, fv.full_config.get()
        )


def _consume_web_server_sockets(config: ConfigType) -> ConfigType:
    """Register socket needs for web_server component."""
    # Web server needs typically 5 concurrent client connections
    # (browser opens connections for page resources, SSE event stream, and POST
    # requests for entity control which may linger before closing)
    web_server_base.add_httpd_clients(5, DOMAIN)
    # Event streams send from the main loop straight to the socket, which would bypass TLS.
    web_server_idf.require_plain_http(DOMAIN)
    return config


sorting_group = {
    cv.Required(CONF_ID): cv.declare_id(cg.int_),
    cv.Required(CONF_NAME): cv.string,
    cv.Optional(CONF_SORTING_WEIGHT): cv.float_,
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(WebServer),
            cv.Optional(CONF_PORT, default=DEFAULT_PORT): cv.port,
            cv.Optional(CONF_VERSION, default=2): cv.one_of(1, 2, 3, int=True),
            cv.Optional(CONF_CSS_URL): cv.string,
            cv.Optional(CONF_CSS_INCLUDE): cv.file_,
            cv.Optional(CONF_JS_URL): cv.string,
            cv.Optional(CONF_JS_INCLUDE): cv.file_,
            cv.Optional(CONF_ENABLE_PRIVATE_NETWORK_ACCESS, default=False): cv.boolean,
            cv.Optional(CONF_ALLOWED_ORIGINS): cv.All(
                cv.ensure_list(validate_origin), cv.Length(min=1)
            ),
            cv.Optional(CONF_AUTH): cv.All(
                cv.Schema(
                    {
                        cv.Required(CONF_USERNAME): cv.All(
                            cv.string_strict, cv.Length(min=1)
                        ),
                        cv.Required(CONF_PASSWORD): cv.sensitive(
                            cv.All(cv.string_strict, cv.Length(min=1))
                        ),
                        cv.Optional(CONF_TYPE): cv.one_of(
                            AUTH_TYPE_BASIC, AUTH_TYPE_DIGEST, lower=True
                        ),
                    }
                ),
                validate_auth_type_deprecated,
            ),
            cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(
                web_server_base.WebServerBase
            ),
            cv.Optional(CONF_INCLUDE_INTERNAL, default=False): cv.boolean,
            cv.Optional(CONF_OTA): cv.boolean,
            cv.Optional(CONF_LOG, default=True): cv.boolean,
            cv.Optional(CONF_LOCAL): cv.boolean,
            cv.Optional(CONF_COMPRESSION, default="gzip"): cv.one_of("gzip", "br"),
            cv.Optional(CONF_SORTING_GROUPS): cv.ensure_list(sorting_group),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(
        [
            PLATFORM_ESP32,
            PLATFORM_ESP8266,
            PLATFORM_BK72XX,
            PLATFORM_LN882X,
            PLATFORM_RP2,
            PLATFORM_RTL87XX,
        ]
    ),
    default_url,
    validate_version_deprecated,
    cv.only_when(CONF_LOCAL, CONF_VERSION, 1, negate=True),
    cv.only_when(CONF_SORTING_GROUPS, CONF_VERSION, 3),
    validate_ota,
    validate_private_network_access,
    _consume_web_server_sockets,
)


async def add_entity_config(entity: MockObj, config: ConfigType) -> None:
    if (data := _get_data()).emitted:
        raise EsphomeError(
            f"{entity} was sorted after the web_server sorting tables were emitted; "
            "do it from to_code, not a FINAL job"
        )
    address = cg.require_static_address(entity, "to be sorted in web_server")
    data.sorting_entities.append(
        SortingEntry(
            cg.RawExpression(address),
            config.get(CONF_SORTING_GROUP_ID),
            config.get(CONF_SORTING_WEIGHT, DEFAULT_SORTING_WEIGHT),
        )
    )


@coroutine_with_priority(CoroPriority.FINAL)
async def _emit_sorting_tables(sorting_groups: list[ConfigType]) -> None:
    """Emit the group and entity sorting tables once every entity has been added."""
    data = _get_data()
    data.emitted = True
    if not sorting_groups and not data.sorting_entities:
        return
    cg.add_define("USE_WEBSERVER_SORTING")
    reason = "entities cannot be added at run time"
    groups = cg.extern_progmem_table(
        "web_server::SORTING_GROUPS",
        [
            cg.ArrayInitializer(
                ProgmemStringRef.static_("from_lit")(
                    cg.shared_progmem_string(group[CONF_NAME])
                ),
                group.get(CONF_SORTING_WEIGHT, DEFAULT_SORTING_WEIGHT),
            )
            for group in sorting_groups
        ],
        count_define="WEBSERVER_SORTING_GROUP_COUNT",
        reason=reason,
        std_array=True,
    )
    group_index = {group[CONF_ID]: i for i, group in enumerate(sorting_groups)}
    cg.extern_progmem_table(
        "web_server::SORTING_ENTITIES",
        [
            cg.ArrayInitializer(
                entry.address,
                # sorting_group_id is any int id, so one that is not a group gets none, as before
                cg.nullptr
                if (index := group_index.get(entry.group_id)) is None
                else UnaryOpExpression("&", groups[index]),
                entry.weight,
            )
            for entry in data.sorting_entities
        ],
        count_define="WEBSERVER_SORTING_ENTITY_COUNT",
        reason=reason,
        std_array=True,
    )


def wifi_is_ap_only(wifi_config: ConfigType | None) -> bool:
    """AP only: an access point and no network to join, so the device is only ever reached
    through its own AP."""
    return (
        wifi_config is not None
        and CONF_AP in wifi_config
        and not wifi_config.get(CONF_NETWORKS)
    )


def custom_frontend(config: ConfigType) -> bool:
    """The config loads its own interface: a URL other than the default. Includes alone
    still depend on the default hosted script, so they do not count."""
    css_url, js_url = DEFAULT_URLS[config[CONF_VERSION]]
    return (
        config.get(CONF_CSS_URL, css_url) != css_url
        or config.get(CONF_JS_URL, js_url) != js_url
    )


def loads_remote_assets(config: ConfigType) -> bool:
    """The hosted page fetches a URL from another host; empty, relative and data URLs
    are served by the device or inline."""
    css_url, js_url = DEFAULT_URLS[config[CONF_VERSION]]
    return any(
        url.lower().startswith(("http://", "https://", "//"))
        for url in (config.get(CONF_CSS_URL, css_url), config.get(CONF_JS_URL, js_url))
    )


def serve_local(config: ConfigType, wifi_config: ConfigType | None) -> bool:
    """Embed the interface for AP only WiFi, which has no internet for the hosted page,
    unless ``local:`` is set or the config brings its own interface. Version 1 has no
    local mode."""
    if (local := config.get(CONF_LOCAL)) is not None:
        return local
    return (
        config[CONF_VERSION] != 1
        and wifi_is_ap_only(wifi_config)
        and not custom_frontend(config)
    )


def _captive_portal_configured(full_config: ConfigType) -> bool:
    # Imported here: captive_portal pulls in wifi, which sensor (through web_server) must not
    from esphome.components.captive_portal import DOMAIN as CAPTIVE_PORTAL_DOMAIN

    return CAPTIVE_PORTAL_DOMAIN in full_config


def serve_captive(config: ConfigType, full_config: ConfigType) -> bool:
    """Serve the embedded interface as a captive portal while the AP is up, unless captive_portal
    owns that role. Port 80 only: the OS probes and the DHCP portal URI never use another port."""
    wifi_config = full_config.get(CONF_WIFI)
    return (
        not _captive_portal_configured(full_config)
        and config[CONF_PORT] == 80
        and wifi_config is not None
        and CONF_AP in wifi_config
        and serve_local(config, wifi_config)
    )


def _final_validate_ap_mode(config: ConfigType) -> None:
    full_config = fv.full_config.get()
    wifi_config = full_config.get(CONF_WIFI)
    captive = serve_captive(config, full_config)
    local = serve_local(config, wifi_config)
    ap_only = wifi_is_ap_only(wifi_config)
    if captive:
        web_server_base.consume_captive_dns_sockets(config, DOMAIN)
    # Surface behavior that the config does not spell out.
    if local and CONF_LOCAL not in config:
        _LOGGER.info(
            "WiFi is AP only: embedding the web interface in the firmware "
            "(local: true, roughly 13 KB of flash for version 2, 78 KB for version 3)%s. "
            "Set 'local: false' to load it from the internet instead.",
            " and serving it as a captive portal on the access point"
            if captive
            else "",
        )
    elif captive:
        _LOGGER.info(
            "web_server will act as a captive portal while the %saccess point is active.",
            "" if ap_only else "fallback ",
        )
    if local and custom_frontend(config):
        _LOGGER.warning(
            "web_server local mode embeds the built-in interface and ignores custom "
            "css_url/js_url values; use css_include/js_include to add local assets."
        )
    # An embedded interface on an AP (AP only, or a fallback with local: true) that is not
    # on port 80 cannot be a captive portal; say so, unless captive_portal has that role.
    if (
        local
        and config[CONF_PORT] != 80
        and wifi_config is not None
        and CONF_AP in wifi_config
        and not _captive_portal_configured(full_config)
    ):
        ap_ip = "192.168.4.1"
        if (manual_ip := wifi_config[CONF_AP].get(CONF_MANUAL_IP)) is not None:
            ap_ip = str(manual_ip[CONF_STATIC_IP])
        _LOGGER.warning(
            "web_server uses port %d, so the interface cannot open automatically on the "
            "%saccess point (captive portal detection only works on port 80); open "
            "http://%s:%d/ manually, or remove 'port:' to use 80.",
            config[CONF_PORT],
            "" if ap_only else "fallback ",
            ap_ip,
            config[CONF_PORT],
        )
    if ap_only and not local and not loads_remote_assets(config):
        if CONF_LOCAL not in config and custom_frontend(config):
            _LOGGER.info(
                "WiFi is AP only but a custom js_url/css_url is set, so the built-in web "
                "interface is not embedded; the device serves the custom one. Set "
                "'local: true' to embed the built-in interface instead."
            )
    elif ap_only and not local:
        # Only local: true embeds once custom URLs are set, whatever else is changed.
        local_true = (
            "'local: true' (which replaces the custom js_url/css_url with the "
            "built-in interface)"
        )
        if config[CONF_VERSION] == 1:
            hint = "Migrate to version 2 or 3"
            if custom_frontend(config):
                hint += f" and set {local_true}"
        elif custom_frontend(config):
            hint = f"Set {local_true}"
        else:
            hint = "Remove 'local: false'"
        _LOGGER.warning(
            "WiFi is AP only and the web_server interface is loaded from the internet, "
            "which browsers on the access point usually cannot reach; the page stays "
            "blank. %s so the interface is embedded in the firmware.",
            hint,
        )


def _final_validate(config: ConfigType) -> None:
    # Called one after the other rather than via cv.All: these return None.
    _final_validate_sorting(config)
    _final_validate_ap_mode(config)


FINAL_VALIDATE_SCHEMA = _final_validate


def build_index_html(config: ConfigType) -> str:
    html = "<!DOCTYPE html><html><head><meta charset=UTF-8><link rel=icon href=data:>"
    css_include = config.get(CONF_CSS_INCLUDE)
    js_include = config.get(CONF_JS_INCLUDE)
    if css_include:
        html += "<link rel=stylesheet href=/0.css>"
    if config[CONF_CSS_URL]:
        html += f'<link rel=stylesheet href="{config[CONF_CSS_URL]}">'
    html += "</head><body>"
    if js_include:
        html += "<script type=module src=/0.js></script>"
    html += "<esp-app></esp-app>"
    if config[CONF_JS_URL]:
        html += f'<script src="{config[CONF_JS_URL]}"></script>'
    html += "</body></html>"
    return html


def build_local_index_html(version: int, config: ConfigType) -> str:
    """Add the custom module before the embedded interface is initialized."""
    source = (
        Path(__file__)
        .with_name(f"server_index_v{version}.html")
        .read_text(encoding="utf-8")
    )
    injection_point = "<!-- ESPHOME_JS_INCLUDE -->"
    if source.count(injection_point) != 1:
        raise ValueError("Embedded web interface JavaScript injection point not found")
    includes = []
    if config.get(CONF_CSS_INCLUDE):
        includes.append("<link rel=stylesheet href=/0.css>")
    if config.get(CONF_JS_INCLUDE):
        includes.append("<script type=module src=/0.js></script>")
    return source.replace(injection_point, "".join(includes), 1)


def add_resource_as_progmem(
    resource_name: str,
    content: str,
    compression: Literal["gzip", "br"] | None = "gzip",
) -> None:
    """Add a resource to progmem."""
    content_encoded = content.encode("utf-8")
    if compression == "br":
        try:
            import brotlicffi as brotli
        except ImportError:
            import brotli

        content_encoded = brotli.compress(content_encoded)
    elif compression == "gzip":
        content_encoded = gzip.compress(content_encoded, mtime=0)
    elif compression is not None:
        raise ValueError(f"Unsupported compression: {compression}")
    cg.extern_progmem_array(
        f"ESPHOME_WEBSERVER_{resource_name}", cg.uint8, list(content_encoded)
    )
    cg.add_global(
        cg.RawExpression(
            f"constexpr size_t ESPHOME_WEBSERVER_{resource_name}_SIZE = {len(content_encoded)}"
        )
    )


@coroutine_with_priority(CoroPriority.WEB)
async def to_code(config: ConfigType) -> None:
    paren = await cg.get_variable(config[CONF_WEB_SERVER_BASE_ID])

    var = cg.new_Pvariable(config[CONF_ID], paren)
    await cg.register_component(var, config)

    CORE.register_controller(var)

    version = config[CONF_VERSION]
    local = serve_local(config, CORE.config.get(CONF_WIFI))

    # Skip the setter when the config matches the C++ initializer (DEFAULT_PORT).
    if (port := config[CONF_PORT]) != DEFAULT_PORT:
        cg.add(paren.set_port(port))
    cg.add_define("USE_WEBSERVER")
    cg.add_define("USE_WEBSERVER_PORT", port)
    if CORE.is_esp32 or CORE.is_libretiny:
        # The event source builds state documents in a 2 KB stack arena; LibreTiny's main task has 8 KB,
        # ESP8266 and RP2040 only 4 KB
        enable_arena()
    cg.add_define("USE_WEBSERVER_VERSION", version)
    if version >= 2:
        if local and (CONF_JS_INCLUDE in config or CONF_CSS_INCLUDE in config):
            add_resource_as_progmem(
                "INDEX_HTML",
                build_local_index_html(version, config),
                compression=config[CONF_COMPRESSION],
            )
        else:
            # Don't compress the index HTML as the data sizes are almost the same.
            add_resource_as_progmem(
                "INDEX_HTML", build_index_html(config), compression=None
            )
    else:
        cg.add(var.set_css_url(config[CONF_CSS_URL]))
        cg.add(var.set_js_url(config[CONF_JS_URL]))
    # OTA is now handled by the web_server OTA platform
    # The CONF_OTA option is kept to allow explicitly disabling OTA for web_server
    # IMPORTANT: This ONLY affects the web_server component, NOT captive_portal
    # Captive portal will still be able to perform OTA updates even when this is set
    if config.get(CONF_OTA) is False:
        cg.add_define("USE_WEBSERVER_OTA_DISABLED")
    # expose_log_ is true in C++; only emit the setter to turn it off.
    if config[CONF_LOG]:
        request_log_listener()  # Request a log listener slot for web server log streaming
    else:
        cg.add(var.set_expose_log(False))
    if config[CONF_ENABLE_PRIVATE_NETWORK_ACCESS]:
        cg.add_define("USE_WEBSERVER_PRIVATE_NETWORK_ACCESS")
    allowed_origins = config.get(CONF_ALLOWED_ORIGINS, [])
    if "*" in allowed_origins:
        # Any origin is allowed, so the check compiles to nothing and no table is stored.
        cg.add_define("USE_WEBSERVER_ALLOW_ANY_ORIGIN")
    elif allowed_origins:
        cg.add_define("USE_WEBSERVER_ALLOWED_ORIGINS")
        # Shared flash table ended by nullptr, so the server stores only a pointer.
        # Set on web_server_base so every handler added through add_handler() uses it.
        cg.add(
            paren.set_allowed_origins(
                cg.shared_progmem_array(
                    "web_server_allowed_origins",
                    cg.const_char_ptr,
                    [*allowed_origins, cg.nullptr],
                )
            )
        )
    if (auth := config.get(CONF_AUTH)) is not None:
        cg.add_define("USE_WEBSERVER_AUTH")
        # The scheme is fixed at build time so the unused Basic/Digest code path is compiled
        # out. Basic is the current default (the absence of this define); an explicit
        # 'type: digest' opts in early. Default changes to digest in 2027.1.0.
        is_digest = auth.get(CONF_TYPE) == AUTH_TYPE_DIGEST
        if is_digest:
            cg.add_define("USE_WEBSERVER_AUTH_DIGEST")
        if is_digest or CORE.is_esp32:
            cg.add(paren.set_auth_username(auth[CONF_USERNAME]))
            cg.add(paren.set_auth_password(auth[CONF_PASSWORD]))
        else:
            # Every non-ESP32 basic auth build takes this path. The ESP8266 and RP2040
            # core base64 encoders wrap output every 72 chars, which breaks
            # ESPAsyncWebServer's basic auth compare for long credentials.
            # Precompute the hash here and let C++ compare the raw header payload.
            basic_hash = base64.b64encode(
                f"{auth[CONF_USERNAME]}:{auth[CONF_PASSWORD]}".encode()
            ).decode()
            cg.add(paren.set_auth_basic_hash(basic_hash))
    if CONF_CSS_INCLUDE in config:
        cg.add_define("USE_WEBSERVER_CSS_INCLUDE")
        path = CORE.relative_config_path(config[CONF_CSS_INCLUDE])
        with path.open(encoding="utf-8") as css_file:
            add_resource_as_progmem("CSS_INCLUDE", css_file.read())
    if CONF_JS_INCLUDE in config:
        cg.add_define("USE_WEBSERVER_JS_INCLUDE")
        path = CORE.relative_config_path(config[CONF_JS_INCLUDE])
        with path.open(encoding="utf-8") as js_file:
            add_resource_as_progmem("JS_INCLUDE", js_file.read())
    # include_internal_ is false in C++; only emit the setter to turn it on.
    if config[CONF_INCLUDE_INTERNAL]:
        cg.add(var.set_include_internal(True))
    if local:
        cg.add_define("USE_WEBSERVER_LOCAL")
    if serve_captive(config, CORE.config):
        # AP mode: DNS server plus redirect of unknown URLs so phones open the interface
        cg.add_define("USE_WEBSERVER_CAPTIVE")
        web_server_base.add_captive_dns_library()
    if config[CONF_COMPRESSION] == "gzip":
        cg.add_define("USE_WEBSERVER_GZIP")

    CORE.add_job(_emit_sorting_tables, config.get(CONF_SORTING_GROUPS, []))


def FILTER_SOURCE_FILES() -> list[str]:
    """Filter out web_server_v1.cpp when version is not 1, and the server on host."""
    files_to_filter: list[str] = []

    # The host has no web server; it builds only sse_chunk.cpp, for its unit tests
    if CORE.is_host:
        files_to_filter.extend(
            (
                "event_source.cpp",
                "list_entities.cpp",
                "web_server.cpp",
                "web_server_v1.cpp",
            )
        )
        return files_to_filter

    # web_server_v1.cpp is only needed when version is 1
    config = CORE.config.get(DOMAIN, {})
    if config.get(CONF_VERSION, 2) != 1:
        files_to_filter.append("web_server_v1.cpp")

    return files_to_filter

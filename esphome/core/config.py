from __future__ import annotations

import logging
import os
from pathlib import Path
import re

from esphome import automation, core
import esphome.codegen as cg
from esphome.config_helpers import (
    filter_source_files_from_defines,
    filter_source_files_from_platform,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_AREA,
    CONF_AREA_ID,
    CONF_AREAS,
    CONF_BUILD_FLAGS,
    CONF_BUILD_PATH,
    CONF_COMMENT,
    CONF_COMPILE_PROCESS_LIMIT,
    CONF_DEBUG_SCHEDULER,
    CONF_DEVICES,
    CONF_ENVIRONMENT_VARIABLES,
    CONF_ESPHOME,
    CONF_FRIENDLY_NAME,
    CONF_ID,
    CONF_INCLUDES,
    CONF_INCLUDES_C,
    CONF_LIBRARIES,
    CONF_MERGE_WARNINGS,
    CONF_MIN_VERSION,
    CONF_NAME,
    CONF_NAME_ADD_MAC_SUFFIX,
    CONF_ON_BOOT,
    CONF_ON_LOOP,
    CONF_ON_SHUTDOWN,
    CONF_ON_UPDATE,
    CONF_PLATFORM,
    CONF_PLATFORMIO_OPTIONS,
    CONF_PRIORITY,
    CONF_PROJECT,
    CONF_TRIGGER_ID,
    CONF_URL,
    CONF_VERSION,
    KEY_CORE,
    PLATFORM_HOST,
    PLATFORM_RP2,
    PlatformFramework,
    __version__ as ESPHOME_VERSION,
)
from esphome.core import (
    CORE,
    KEY_CONTROLLER_REGISTRY_CONTROLLERS,
    CoroPriority,
    TimePeriodMilliseconds,
    app_lists,
    coroutine_with_priority,
)
from esphome.core.entity_types import ENTITY_PLATFORMS
from esphome.cpp_generator import ExternTableDefinitionExpression
from esphome.cpp_helpers import add_component_counts
import esphome.final_validate as fv
from esphome.helpers import (
    copy_file_if_changed,
    cpp_string_escape,
    fnv1a_32bit_hash,
    get_str_env,
    get_usable_cpu_count,
    walk_files,
)
from esphome.types import ConfigType

CONF_CONTACT = "contact"
CONF_LOOP_INTERVAL = "loop_interval"
CONF_RELATION = "relation"
CONF_SBOM = "sbom"
CONF_SUPPLIER = "supplier"
CONF_SUSPEND_LOOP = "suspend_loop"
CONF_FRIENDLY_NAME_SEPARATOR = "friendly_name_separator"

# Application::loop_interval_ when loop_interval is not set. Make sure to align with application.h
DEFAULT_LOOP_INTERVAL = TimePeriodMilliseconds(milliseconds=16)

_LOGGER = logging.getLogger(__name__)

# C++ variable names and separators for app name buffers (used with MAC suffix)
_APP_NAME_BUF_VAR = "esphome_app_name_buf"
_APP_NAME_MAC_SEP = "-"
_APP_FRIENDLY_NAME_BUF_VAR = "esphome_app_friendly_name_buf"
_APP_FRIENDLY_NAME_MAC_SEP = " "
# Placeholder suffix for MAC address (last 6 hex chars)
_MAC_SUFFIX_PLACEHOLDER = "XXXXXX"


def make_app_name_cpp(
    value: str, var_name: str, sep: str, *, add_mac_suffix: bool
) -> tuple[str, str | None, int]:
    """Compute C++ expression and optional global declaration for an app name.

    Returns (cpp_expr, global_decl_or_none, byte_length).
    - cpp_expr: The C++ expression the StringRef points at (var name or string literal).
    - global_decl: A static char[] declaration string, or None if not needed.
    - byte_length: The UTF-8 byte length of the string value.
    """
    if add_mac_suffix:
        buf_value = "" if not value else f"{value}{sep}{_MAC_SUFFIX_PLACEHOLDER}"
        escaped = cpp_string_escape(buf_value)
        return (
            var_name,
            f"static char {var_name}[] = {escaped};",
            len(buf_value.encode("utf-8")),
        )
    if not value:
        return '""', None, 0
    return cpp_string_escape(value), None, len(value.encode("utf-8"))


StartupCallback = cg.esphome_ns.class_("StartupCallback", cg.Component)
ShutdownCallback = cg.esphome_ns.class_("ShutdownCallback", cg.Component)
LoopCallback = cg.esphome_ns.class_("LoopCallback", cg.Component)
ProjectUpdateCallback = cg.esphome_ns.class_("ProjectUpdateCallback", cg.Component)
Device = cg.esphome_ns.class_("Device")
DeviceRelation = cg.esphome_ns.enum("DeviceRelation", is_class=True)
DEVICE_RELATIONS: dict[str, cg.MockObj] = DeviceRelation.options(
    "via", "child", prefix="DEVICE_RELATION_"
)
# Relation the C++ getter and field use when nothing sets one, and the API's default
DEFAULT_DEVICE_RELATION: str = "via"
# Define for a relation shared by every device
SHARED_DEVICE_RELATION_DEFINES: dict[str, str | None] = {
    DEFAULT_DEVICE_RELATION: None,
    "child": "USE_DEVICE_RELATION_ALL_CHILD",
}
Area = cg.esphome_ns.class_("Area")

VALID_INCLUDE_EXTS = {".h", ".hpp", ".tcc", ".ino", ".cpp", ".c"}


def validate_hostname(config):
    # Keep in sync with ESPHOME_DEVICE_NAME_MAX_LEN in esphome/core/entity_base.h
    if not config[CONF_NAME]:
        raise cv.Invalid("Hostname must not be empty", path=[CONF_NAME])
    max_length = 31
    if config[CONF_NAME_ADD_MAC_SUFFIX]:
        max_length -= 7  # "-AABBCC" is appended when add mac suffix option is used
    if len(config[CONF_NAME]) > max_length:
        raise cv.Invalid(
            f"Hostnames can only be {max_length} characters long", path=[CONF_NAME]
        )
    if "_" in config[CONF_NAME]:
        _LOGGER.warning(
            "'%s': Using the '_' (underscore) character in the hostname is discouraged "
            "as it can cause problems with some DHCP and local name services. "
            "For more information, see https://esphome.io/guides/faq/#why-shouldnt-i-use-underscores-in-my-device-name",
            config[CONF_NAME],
        )
    return config


# DeviceInfoResponse sends the friendly name as a short string (encode_short_string_force in api/proto.h)
FRIENDLY_NAME_WITH_SUFFIX_MAX_LEN = 127


def validate_friendly_name_with_suffix(config: ConfigType) -> ConfigType:
    if not config[CONF_NAME_ADD_MAC_SUFFIX] or not config[CONF_FRIENDLY_NAME]:
        return config
    full = f"{config[CONF_FRIENDLY_NAME]}{config[CONF_FRIENDLY_NAME_SEPARATOR]}{_MAC_SUFFIX_PLACEHOLDER}"
    if (length := len(full.encode("utf-8"))) > FRIENDLY_NAME_WITH_SUFFIX_MAX_LEN:
        raise cv.Invalid(
            f"friendly_name with {CONF_FRIENDLY_NAME_SEPARATOR} and the MAC suffix is {length} "
            f"bytes; at most {FRIENDLY_NAME_WITH_SUFFIX_MAX_LEN} fit",
            path=[CONF_FRIENDLY_NAME],
        )
    return config


def validate_ids_and_references(config: ConfigType) -> ConfigType:
    """Validate that there are no hash collisions between IDs and that area_id references are valid.

    This validation is critical because we use 32-bit hashes for performance on microcontrollers.
    By detecting collisions at compile time, we prevent any runtime issues while maintaining
    optimal performance on 32-bit platforms. In practice, with typical deployments having only
    a handful of areas and devices, hash collisions are virtually impossible.
    """

    # Helper to check hash collisions
    def check_hash_collision(
        id_obj: core.ID,
        hash_dict: dict[int, str],
        item_type: str,
        path: list[str | int],
    ) -> None:
        hash_val: int = fnv1a_32bit_hash(id_obj.id)
        if hash_val in hash_dict and hash_dict[hash_val] != id_obj.id:
            raise cv.Invalid(
                f"{item_type} ID '{id_obj.id}' with hash {hash_val} collides with "
                f"existing {item_type.lower()} ID '{hash_dict[hash_val]}'",
                path=path,
            )
        hash_dict[hash_val] = id_obj.id

    # Collect all areas
    all_areas: list[tuple[dict[str, str | core.ID], str]] = []
    if CONF_AREA in config:
        all_areas.append((config[CONF_AREA], CONF_AREA))
    all_areas.extend((area, CONF_AREAS) for area in config.get(CONF_AREAS, []))

    # Validate area hash collisions and collect IDs
    area_hashes: dict[int, str] = {}
    area_ids: set[str] = set()
    for area, key in all_areas:
        area_id: core.ID = area[CONF_ID]
        check_hash_collision(area_id, area_hashes, "Area", [key, area_id.id])
        area_ids.add(area_id.id)

    # Validate device hash collisions and area references
    device_hashes: dict[int, str] = {}
    for device in config.get(CONF_DEVICES, []):
        device_id: core.ID = device[CONF_ID]
        check_hash_collision(
            device_id, device_hashes, "Device", [CONF_DEVICES, device_id.id]
        )

    return config


def get_loop_interval() -> TimePeriodMilliseconds:
    """Return the main loop interval of the configuration; for final validation."""
    return fv.full_config.get()[CONF_ESPHOME].get(
        CONF_LOOP_INTERVAL, DEFAULT_LOOP_INTERVAL
    )


def environment_variables() -> dict[str, str]:
    """Return the build's environment variables from the configuration; for final
    validation and code generation."""
    # CORE.config is set only after validation, full_config only during it
    config = fv.full_config.get(CORE.config)
    return config[CONF_ESPHOME][CONF_ENVIRONMENT_VARIABLES]


def debug_scheduler_enabled() -> bool:
    """Whether the configuration turns on debug_scheduler; for code generation."""
    return CORE.config[CONF_ESPHOME][CONF_DEBUG_SCHEDULER]


def suspend_loop_enabled() -> bool:
    """Whether the configuration turns on suspend_loop; for code generation."""
    return CORE.config[CONF_ESPHOME][CONF_SUSPEND_LOOP]


# A watchdog feed interval or loop sleep with no limit
NO_LIMIT_MS = 0xFFFFFFFF


def loop_wdt_limits_ms() -> tuple[int, int]:
    """Return the main loop's watchdog feed interval and maximum sleep in ms; NO_LIMIT_MS for none.

    The feed interval rate-limits arch_feed_wdt() in Application::loop(); component loops and scheduler
    items still feed after every op. The loop wakes at least every maximum sleep, which clears that limit.
    """
    if CORE.is_esp8266:
        # Soft WDT ~1.6 s, HW WDT ~6 s, and one long iteration (mDNS reply, wifi scan, OTA verify) can
        # take hundreds of ms. The SDK feeds both while the loop sleeps; os_timer_arm() caps a sleep at
        # 0x68D7A3 ms without system_timer_reinit().
        return 100, 0x68D7A3
    if CORE.is_esp32:
        from esphome.components.esp32 import (
            effective_task_wdt_timeout_ms,
            task_wdt_loop_limits_ms,
        )

        if (wdt_ms := effective_task_wdt_timeout_ms()) == 0:
            # watchdog_timeout: 0s, nothing to feed and nothing caps the sleep
            return NO_LIMIT_MS, NO_LIMIT_MS
        # The task WDT the firmware gets, sdkconfig override included
        return task_wdt_loop_limits_ms(wdt_ms)
    # LibreTiny sets the BK72xx HW WDT to 10 s and the BDK busy-waits 200 us per reload, see WCMD_RELOAD_PERIOD:
    # https://github.com/libretiny-eu/framework-beken-bdk/blob/44800e7451ea30fbcbd3bb6e905315de59349fee/beken378/driver/wdt/wdt.c#L75-L87
    feed_ms = 2000 if CORE.is_bk72xx else 300
    if CORE.is_host:
        # No watchdog on host, so nothing caps the sleep
        return feed_ms, NO_LIMIT_MS
    return feed_ms, 2 * feed_ms


def validate_loop_interval(config: ConfigType) -> ConfigType:
    if CONF_LOOP_INTERVAL in config:
        _, max_loop = loop_wdt_limits_ms()
        if config[CONF_LOOP_INTERVAL].total_milliseconds > max_loop:
            _LOGGER.warning(
                "%s of %s exceeds the %sms maximum sleep on this platform; the loop will still "
                "wake every %sms.%s",
                CONF_LOOP_INTERVAL,
                config[CONF_LOOP_INTERVAL],
                max_loop,
                max_loop,
                " Raise esp32.watchdog_timeout to sleep longer."
                if CORE.is_esp32
                else "",
            )
    return config


def valid_include(value: str) -> str:
    # Look for "<...>" includes
    if value.startswith("<") and value.endswith(">"):
        return value
    try:
        return str(cv.directory(value))
    except cv.Invalid:
        pass
    path = cv.file_(value)
    ext = path.suffix
    if ext not in VALID_INCLUDE_EXTS:
        raise cv.Invalid(
            f"Include has invalid file extension {ext} - valid extensions are {', '.join(VALID_INCLUDE_EXTS)}"
        )
    return str(path)


def valid_project_name(value: str):
    if value.count(".") != 1:
        raise cv.Invalid("project name needs to have a namespace")
    return value


# The checks below match esp-idf-sbom's, which aborts on a value they reject
def _sbom_email(value: str) -> str:
    value = cv.string_strict(value)
    if re.fullmatch(r"[^@\s]+@[^@\s]+\.[^@\s]+", value) is None:
        raise cv.Invalid("Expected an email address")
    return value


def _sbom_url(value: str) -> str:
    value = cv.url(value)
    if not value.startswith(("http://", "https://")):
        raise cv.Invalid("Expected an http or https URL")
    return value


def _sbom_supplier(value: str) -> str:
    value = cv.string_strict(value).strip()
    if not value:
        raise cv.Invalid("Supplier name must not be empty")
    if any(c in value for c in "()\n\r"):
        raise cv.Invalid("Supplier name must not contain parentheses or line breaks")
    return value


def _sbom_platform(value: ConfigType) -> ConfigType:
    # Only ESP-IDF builds produce the manifests esp-idf-sbom reads
    if not CORE.is_esp32:
        raise cv.Invalid(
            f"SBOM details are only used on ESP32, not on {CORE.target_platform}"
        )
    return value


SBOM_SCHEMA = cv.All(
    _sbom_platform,
    cv.Schema(
        {
            cv.Required(CONF_SUPPLIER): _sbom_supplier,
            cv.Optional(CONF_CONTACT): _sbom_email,
            cv.Optional(CONF_URL): _sbom_url,
        }
    ),
    cv.has_at_least_one_key(CONF_CONTACT, CONF_URL),
)


if "ESPHOME_DEFAULT_COMPILE_PROCESS_LIMIT" in os.environ:
    _compile_process_limit_default = min(
        int(os.environ["ESPHOME_DEFAULT_COMPILE_PROCESS_LIMIT"]), get_usable_cpu_count()
    )
else:
    _compile_process_limit_default = cv.UNDEFINED

# Keep in sync with ESPHOME_FRIENDLY_NAME_MAX_LEN in esphome/core/entity_base.h
FRIENDLY_NAME_MAX_LEN = 120

# Max device class string length (47 chars + null = 48-byte PROGMEM buffer)
# Keep in sync with MAX_DEVICE_CLASS_LENGTH in esphome/core/entity_base.h:
# DEVICE_CLASS_MAX_LENGTH == MAX_DEVICE_CLASS_LENGTH - 1 (C++ includes the null)
DEVICE_CLASS_MAX_LENGTH = 47


# Max icon string length (63 chars + null = 64-byte PROGMEM buffer)
# Keep in sync with MAX_ICON_LENGTH in esphome/core/entity_base.h
ICON_MAX_LENGTH = 63

# Max unit of measurement string length
UNIT_OF_MEASUREMENT_MAX_LENGTH = 63

# Max project name/version string length (must fit in single-byte varint for proto encoding)
PROJECT_MAX_LENGTH = 127

# Max board/model string length (must fit in single-byte varint for proto encoding)
BOARD_MAX_LENGTH = 127

# Keep in sync with ESPHOME_COMMENT_SIZE_MAX in esphome/core/application.h
# (C++ side includes the null terminator).
COMMENT_MAX_LEN = 255

AREA_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ID): cv.declare_id(Area),
        cv.Required(CONF_NAME): cv.All(
            cv.string_no_slash, cv.ByteLength(max=FRIENDLY_NAME_MAX_LEN)
        ),
    }
)

DEVICE_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ID): cv.declare_id(Device),
        cv.Required(CONF_NAME): cv.All(
            cv.string_no_slash, cv.ByteLength(max=FRIENDLY_NAME_MAX_LEN)
        ),
        cv.Optional(CONF_AREA_ID): cv.use_id(Area),
        cv.Required(CONF_RELATION): cv.enum(DEVICE_RELATIONS, lower=True),
    }
)


def validate_area_config(config: dict | str) -> dict[str, str | core.ID]:
    return cv.maybe_simple_value(AREA_SCHEMA, key=CONF_NAME)(config)


def _validate_suspend_loop(value: bool) -> bool:
    # host and RP2 platforms have unwakeable delay fallbacks, so suspending the main loop is unsafe
    if value and CORE.target_platform in [PLATFORM_HOST, PLATFORM_RP2]:
        raise cv.Invalid(
            f"Suspend loop is not available on {CORE.target_platform} platform"
        )
    return value


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_NAME): cv.valid_name,
            # Keep max=120 in sync with OBJECT_ID_MAX_LEN in esphome/core/entity_base.h
            cv.Optional(CONF_FRIENDLY_NAME, ""): cv.All(
                cv.string_no_slash, cv.ByteLength(max=FRIENDLY_NAME_MAX_LEN)
            ),
            cv.Optional(CONF_AREA): validate_area_config,
            cv.Optional(CONF_COMMENT): cv.All(
                cv.string, cv.ByteLength(max=COMMENT_MAX_LEN)
            ),
            cv.Required(CONF_BUILD_PATH, visibility=cv.Visibility.YAML_ONLY): cv.string,
            cv.Optional(
                CONF_PLATFORMIO_OPTIONS,
                default={},
                visibility=cv.Visibility.YAML_ONLY,
            ): cv.Schema(
                {
                    cv.string_strict: cv.Any([cv.string], cv.string),
                }
            ),
            cv.Optional(
                CONF_BUILD_FLAGS, default=[], visibility=cv.Visibility.YAML_ONLY
            ): cv.ensure_list(cv.string_strict),
            cv.Optional(
                CONF_ENVIRONMENT_VARIABLES,
                default={},
                visibility=cv.Visibility.YAML_ONLY,
            ): cv.Schema(
                {
                    cv.string_strict: cv.string,
                }
            ),
            cv.Optional(CONF_ON_BOOT): automation.validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(StartupCallback),
                    cv.Optional(CONF_PRIORITY, default=600.0): cv.float_,
                }
            ),
            cv.Optional(CONF_ON_SHUTDOWN): automation.validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShutdownCallback),
                    cv.Optional(CONF_PRIORITY, default=600.0): cv.float_,
                }
            ),
            cv.Optional(CONF_ON_LOOP): automation.validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(LoopCallback),
                }
            ),
            cv.Optional(
                CONF_INCLUDES, default=[], visibility=cv.Visibility.YAML_ONLY
            ): cv.ensure_list(valid_include),
            cv.Optional(
                CONF_INCLUDES_C, default=[], visibility=cv.Visibility.YAML_ONLY
            ): cv.ensure_list(valid_include),
            cv.Optional(
                CONF_LIBRARIES, default=[], visibility=cv.Visibility.YAML_ONLY
            ): cv.ensure_list(cv.string_strict),
            cv.Optional(CONF_NAME_ADD_MAC_SUFFIX, default=False): cv.boolean,
            cv.Optional(
                CONF_FRIENDLY_NAME_SEPARATOR, default=_APP_FRIENDLY_NAME_MAC_SEP
            ): cv.All(cv.string_no_slash, cv.ByteLength(max=3)),
            cv.Optional(CONF_MERGE_WARNINGS, default=True): cv.boolean,
            cv.Optional(
                CONF_DEBUG_SCHEDULER, default=False, visibility=cv.Visibility.YAML_ONLY
            ): cv.boolean,
            cv.Optional(
                CONF_LOOP_INTERVAL, visibility=cv.Visibility.YAML_ONLY
            ): cv.uint16_milliseconds(min="1ms"),
            cv.Optional(
                CONF_SUSPEND_LOOP, default=False, visibility=cv.Visibility.YAML_ONLY
            ): cv.All(
                cv.boolean,
                _validate_suspend_loop,
            ),
            cv.Optional(CONF_PROJECT): cv.Schema(
                {
                    cv.Required(CONF_NAME): cv.All(
                        cv.string_strict,
                        valid_project_name,
                        cv.ByteLength(max=PROJECT_MAX_LENGTH),
                    ),
                    cv.Required(CONF_VERSION): cv.All(
                        cv.string_strict, cv.ByteLength(max=PROJECT_MAX_LENGTH)
                    ),
                    cv.Optional(CONF_SBOM): SBOM_SCHEMA,
                    cv.Optional(CONF_ON_UPDATE): automation.validate_automation(
                        {
                            cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(
                                ProjectUpdateCallback
                            ),
                        }
                    ),
                }
            ),
            cv.Optional(
                CONF_MIN_VERSION,
                default=ESPHOME_VERSION,
                visibility=cv.Visibility.ADVANCED,
            ): cv.All(cv.version_number, cv.validate_esphome_version),
            cv.Optional(
                CONF_COMPILE_PROCESS_LIMIT,
                default=_compile_process_limit_default,
                visibility=cv.Visibility.ADVANCED,
            ): cv.int_range(min=1, max=get_usable_cpu_count()),
            cv.Optional(CONF_AREAS, default=[]): cv.ensure_list(AREA_SCHEMA),
            cv.Optional(CONF_DEVICES, default=[]): cv.ensure_list(DEVICE_SCHEMA),
        }
    ),
    validate_hostname,
    validate_friendly_name_with_suffix,
)


PRELOAD_CONFIG_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NAME): cv.valid_name,
        cv.Optional(CONF_BUILD_PATH): cv.string,
        cv.Optional(CONF_PLATFORM): cv.invalid(
            "Please remove the `platform` key from the [esphome] block and use the correct platform component. This style of configuration has now been removed."
        ),
        cv.Optional(CONF_MIN_VERSION, default=ESPHOME_VERSION): cv.All(
            cv.version_number, cv.validate_esphome_version
        ),
    },
    extra=cv.ALLOW_EXTRA,
)


def _is_target_platform(name):
    from esphome.loader import get_component

    try:
        return get_component(name, True).is_target_platform
    except KeyError:
        pass
    except ImportError:
        pass
    return False


def _list_target_platforms():
    target_platforms = []
    root = Path(__file__).parents[1]
    for path in (root / "components").iterdir():
        if not path.is_dir():
            continue
        if not (path / "__init__.py").is_file():
            continue
        if _is_target_platform(path.name):
            target_platforms += [path.name]
    return target_platforms


def _sort_includes_by_type(includes: list[str]) -> tuple[list[str], list[str]]:
    system_includes = []
    other_includes = []
    for include in includes:
        if include.startswith("<") and include.endswith(">"):
            system_includes.append(include)
        else:
            other_includes.append(include)
    return system_includes, other_includes


def preload_core_config(config, result) -> str:
    with cv.prepend_path(CONF_ESPHOME):
        conf = PRELOAD_CONFIG_SCHEMA(config[CONF_ESPHOME])

    CORE.name = conf[CONF_NAME]
    CORE.friendly_name = conf.get(CONF_FRIENDLY_NAME)
    # Record the node's area name now (substitutions are already resolved at this
    # point). storage.json is written before to_code() runs, so deferring this to
    # to_code() left the area as null in storage.json. The value here is the raw
    # post-substitution form (a plain string or a {name: ...} mapping). Assign
    # unconditionally (like friendly_name) so a config without an area never
    # inherits a stale value from a previous load in a long-running process, and
    # use .get() so a malformed mapping surfaces later as a proper validation
    # error rather than a KeyError here. to_code() sets it again from the
    # validated config, which yields the same name.
    area = conf.get(CONF_AREA)
    CORE.area = area.get(CONF_NAME) if isinstance(area, dict) else area
    CORE.data[KEY_CORE] = {}

    if CONF_BUILD_PATH not in conf:
        build_path = Path(get_str_env("ESPHOME_BUILD_PATH", "build"))
        conf[CONF_BUILD_PATH] = str(build_path / CORE.name)
    CORE.build_path = CORE.data_dir / conf[CONF_BUILD_PATH]

    target_platforms = []

    for domain in config:
        if domain.startswith("."):
            continue
        if _is_target_platform(domain):
            target_platforms += [domain]

    if not target_platforms:
        raise cv.Invalid(
            "Platform missing. You must include one of the available platform keys: "
            + ", ".join(_list_target_platforms()),
            [CONF_ESPHOME],
        )
    if len(target_platforms) > 1:
        raise cv.Invalid(
            f"Found multiple target platform blocks: {', '.join(target_platforms)}. Only one is allowed.",
            [target_platforms[0]],
        )

    config[CONF_ESPHOME] = conf
    return target_platforms[0]


def include_file(path: Path, basename: Path, is_c_header: bool = False):
    parts = basename.parts
    dst = CORE.relative_src_path(*parts)
    copy_file_if_changed(path, dst)

    ext = path.suffix
    if ext in [".h", ".hpp", ".tcc"]:
        # Header, add include statement
        if is_c_header:
            # Wrap in extern "C" block for C headers
            cg.add_global(
                cg.RawStatement(f'extern "C" {{\n  #include "{basename}"\n}}')
            )
        else:
            # Regular include
            cg.add_global(cg.RawStatement(f'#include "{basename}"'))


ARDUINO_GLUE_CODE = """\
#undef yield
#define yield() esphome::yield()
#undef millis
#define millis() esphome::millis()
#undef micros
#define micros() esphome::micros()
#undef delay
#define delay(x) esphome::delay(x)
#undef delayMicroseconds
#define delayMicroseconds(x) esphome::delayMicroseconds(x)
"""


@coroutine_with_priority(CoroPriority.WORKAROUNDS)
async def add_arduino_global_workaround():
    # The Arduino framework defined these itself in the global
    # namespace. For the esphome codebase that is not a problem,
    # but when custom code
    #   1. writes `millis()` for example AND
    #   2. has `using namespace esphome;` like our guides suggest
    # Then the compiler will complain that the call is ambiguous
    # Define a hacky macro so that the call is never ambiguous
    # and always uses the esphome namespace one.
    # See also https://github.com/esphome/issues/issues/2510
    # Priority -999 so that it runs before adding includes, as those
    # also might reference these symbols
    for line in ARDUINO_GLUE_CODE.splitlines():
        cg.add_global(cg.RawStatement(line))


@coroutine_with_priority(CoroPriority.FINAL)
async def add_includes(includes: list[str], is_c_header: bool = False) -> None:
    # After the id declarations, so the headers can use id(x); the generated function bodies
    # and flash tables come later still, so their lambdas can use the headers.
    for include in includes:
        path = CORE.relative_config_path(include)
        if path.is_dir():
            # Directory, copy tree
            for p in walk_files(path):
                basename = p.relative_to(path.parent)
                include_file(p, basename, is_c_header)
        else:
            # Copy file
            basename = Path(path.name)
            include_file(path, basename, is_c_header)


def _add_library_str(lib: str) -> None:
    if "@" in lib:
        name, vers = lib.split("@", 1)
        cg.add_library(name, vers)
    elif "://" in lib or lib.split("=", 1)[-1].startswith("file:"):
        # A repository or URL source. Also catch a ``file:`` source spelled with
        # fewer than two slashes (e.g. ``file:lib_dev``) so it reaches the
        # file:// handling and its clear error, rather than a registry lookup.
        if "=" in lib:
            name, repo = lib.split("=", 1)
            cg.add_library(name, None, repo)
        else:
            cg.add_library(None, None, lib)
    else:
        cg.add_library(lib, None)


# platformio_options keys the native ESP8266 Arduino generator (a later PR
# in this chain) will honor; its ignored-option warning will consume the same
# list so the two cannot drift
NATIVE_ARDUINO_PIO_OPTIONS = frozenset(
    {"board_build.f_cpu", "board_build.ldscript", "board_upload.maximum_size"}
)
# The full set that survives into CORE.platformio_options under the native
# arduino toolchain: lib_ignore is the only specially-translated key below
# that is stored rather than translated away. Consumed by the esp8266 native
# backend (later in this chain) for its ignored-option warning; defined here
# so it stays adjacent to the routing.
# build_src_flags and board_build.flash_mode are not user-routable, so
# not in the set above
NATIVE_ARDUINO_CONSUMED_PIO_OPTIONS = NATIVE_ARDUINO_PIO_OPTIONS | {
    "lib_ignore",
    "build_src_flags",
    "board_build.flash_mode",
}


@coroutine_with_priority(CoroPriority.FINAL)
async def _add_platformio_options(pio_options: dict[str, str | list[str]]) -> None:
    if CORE.using_native_toolchain:
        # The native builds don't read platformio.ini; honor the options
        # with a native equivalent and warn about the rest, which would
        # otherwise be silently ignored.
        for key, val in pio_options.items():
            vals = [val] if isinstance(val, str) else val
            if key == CONF_BUILD_FLAGS:
                # Deprecated: esphome->build_flags is the native equivalent.
                # Remove before 2026.12.0
                _LOGGER.warning(
                    "esphome->platformio_options->build_flags is deprecated; use "
                    "esphome->build_flags instead. Support for it will be removed "
                    "in 2026.12.0."
                )
                for flag in vals:
                    cg.add_build_flag(flag)
            elif key == "build_unflags":
                # Native equivalent: add_build_unflag (honored token-level by
                # the arduino generator; the IDF generator warns there)
                for flag in vals:
                    CORE.add_build_unflag(flag)
            elif key == "lib_deps":
                # Routed through the regular library mechanism so the
                # libraries reach the native backend's converter (IDF
                # components, or the ESP8266 native library resolution)
                for lib in vals:
                    _add_library_str(lib)
            elif key == "lib_ignore":
                # Read by the shared library conversion (lib_ignore_set in
                # platformio/library.py); filters top-level libraries and
                # discovered dependencies
                cg.add_platformio_option(key, vals)
            elif (
                key in NATIVE_ARDUINO_PIO_OPTIONS
                and CORE.using_toolchain_arduino
                and vals
            ):
                # The esp8266 native generator reads these as scalars; the
                # schema also permits the list form, where the last value
                # wins like a later platformio.ini line (an empty list falls
                # through to the ignored-option warning). Other native
                # toolchains have no equivalent and fall through too.
                cg.add_platformio_option(key, vals[-1])
            elif key != "upload_speed" and not (
                key == "board_upload.flash_size" and CORE.using_toolchain_arduino
            ):
                # upload_speed is read from the raw config at upload time.
                # board_upload.flash_size is dropped silently on arduino:
                # PlatformIO's esp8266 builder never reads it either, and
                # published configs (Athom) commonly set it.
                _LOGGER.warning(
                    "esphome->platformio_options->%s is ignored when building with "
                    "the native '%s' toolchain",
                    key,
                    CORE.toolchain.value,
                )
        return
    # Add includes at the very end, so that they override everything
    for key, val in pio_options.items():
        if key in ["build_flags", "lib_ignore"] and not isinstance(val, list):
            val = [val]
        cg.add_platformio_option(key, val)


@coroutine_with_priority(CoroPriority.FINAL)
async def _add_build_flags(flags: list[str]) -> None:
    for flag in flags:
        cg.add_build_flag(flag)


@coroutine_with_priority(CoroPriority.FINAL)
async def _add_environment_variables(env_vars: dict[str, str]) -> None:
    # Set environment variables for the build process
    os.environ.update(env_vars)


@coroutine_with_priority(CoroPriority.AUTOMATION)
async def _add_automations(config):
    for key, component_class in (
        (CONF_ON_BOOT, StartupCallback),
        (CONF_ON_SHUTDOWN, ShutdownCallback),
        (CONF_ON_LOOP, LoopCallback),
    ):
        for conf in config.get(key, []):
            await automation.build_component_automation(
                conf, component_class, conf.get(CONF_PRIORITY)
            )


@coroutine_with_priority(CoroPriority.FINAL)
async def _add_platform_defines() -> None:
    # Generate compile-time defines for platforms that have actual entities
    # Only add USE_* and count defines when there are entities
    for platform_name, count in sorted(CORE.platform_counts.items()):
        if count <= 0:
            continue

        # Entity list types get their defines with the lists (esphome/core/app_lists.py)
        if platform_name in ENTITY_PLATFORMS:
            continue
        cg.add_define(f"ESPHOME_ENTITY_{platform_name.upper()}_COUNT", count)
        cg.add_define(app_lists.use_define(platform_name))


@coroutine_with_priority(CoroPriority.FINAL)
async def _add_controller_registry_dispatch() -> None:
    # controller_dispatch.h defines ControllerRegistry::notify_*() as direct
    # calls on the controllers returned by esphome_controllers(), emitted as
    #   static auto esphome_controllers() { return std::tuple{a, b}; }
    controllers = CORE.data.get(KEY_CONTROLLER_REGISTRY_CONTROLLERS)
    if not controllers:
        return
    cg.add_define("USE_CONTROLLER_REGISTRY")
    controllers = cg.ArrayInitializer(*controllers)
    cg.add_global(cg.RawStatement("#include <tuple>"))
    cg.add_global(
        cg.RawStatement(
            f"static auto esphome_controllers() {{ return std::tuple{controllers}; }}"
        )
    )
    cg.add_global(cg.RawStatement('#include "esphome/core/controller_dispatch.h"'))


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config: ConfigType) -> None:
    # using namespace esphome is hardcoded in writer.py to guarantee it
    # precedes all variable declarations regardless of coroutine priority.

    # These can be used by user lambdas, put them to default scope
    # picolibc (IDF 6.0+) declares isnan in global scope, conflicting with using std::isnan
    cg.add_global(cg.RawStatement("#ifndef __PICOLIBC__"))
    cg.add_global(cg.RawExpression("using std::isnan"))
    cg.add_global(cg.RawStatement("#endif"))
    # picolibc's stdlib.h only declares int abs(int), so an unqualified abs() on a
    # float in a lambda would silently truncate. Pull in the std:: overloads.
    cg.add_global(cg.RawExpression("using std::abs"))
    cg.add_global(cg.RawExpression("using std::min"))
    cg.add_global(cg.RawExpression("using std::max"))

    # Construct App via placement new — see application.cpp for storage details.
    # No parens: `Application()` would zero-fill storage that is already zero.
    cg.add_global(cg.RawStatement("#include <new>"))
    cg.add(cg.RawExpression("new (&App) Application"))
    feed_ms, max_sleep_ms = loop_wdt_limits_ms()
    cg.add_define("ESPHOME_WDT_FEED_INTERVAL_MS", feed_ms)
    cg.add_define("ESPHOME_LOOP_MAX_SLEEP_MS", max_sleep_ms)
    name = config[CONF_NAME]
    friendly_name = config[CONF_FRIENDLY_NAME]
    name_add_mac_suffix = config[CONF_NAME_ADD_MAC_SUFFIX]

    # Constant-initialized PROGMEM objects declared in application.h, so they sit in flash rather than in App
    for value, var_name, ref_name, sep in (
        (name, _APP_NAME_BUF_VAR, "esphome::APP_NAME", _APP_NAME_MAC_SEP),
        (
            friendly_name,
            _APP_FRIENDLY_NAME_BUF_VAR,
            "esphome::APP_FRIENDLY_NAME",
            config[CONF_FRIENDLY_NAME_SEPARATOR],
        ),
    ):
        cpp_expr, global_decl, byte_len = make_app_name_cpp(
            value, var_name, sep, add_mac_suffix=name_add_mac_suffix
        )
        if global_decl is not None:
            cg.add_global(cg.RawStatement(global_decl))
        cg.add_global(
            ExternTableDefinitionExpression(
                ref_name, cg.StringRef(cg.RawExpression(cpp_expr), byte_len), True
            )
        )
    if name_add_mac_suffix:
        cg.add_define("ESPHOME_NAME_ADD_MAC_SUFFIX")
    cg.add(cg.App.pre_setup())
    CORE.add_job(add_component_counts)

    # Pre-init the list with exact capacity so calculate_looping_components_()
    # can skip the counting pass; the storage is emitted by add_component_counts()
    cg.add(
        cg.RawExpression(
            "App.looping_components_.init(std::span<Component *>("
            "looping_components_storage, ESPHOME_LOOPING_COMPONENT_COUNT))"
        )
    )

    CORE.add_job(_add_platform_defines)
    app_lists.schedule_emit()
    CORE.add_job(_add_controller_registry_dispatch)

    CORE.add_job(_add_automations, config)

    if not (
        CORE.using_toolchain_esp_idf
        or CORE.using_toolchain_sdk_nrf
        or CORE.using_toolchain_zephyr
    ):
        cg.add_build_flag("-fno-exceptions")

    # Libraries
    for lib in config[CONF_LIBRARIES]:
        _add_library_str(lib)

    cg.add_build_flag("-Wno-unused-variable")
    cg.add_build_flag("-Wno-unused-but-set-variable")
    cg.add_build_flag("-Wno-sign-compare")
    cg.add_build_flag("-Wno-unused-function")
    # C++20 deprecated ++/--, compound assignment, and chained assignment on
    # volatile lvalues; GCC warns via -Wvolatile, on by default at gnu++20.
    # C++23 (P2327R1) removed the deprecation for compound assignment, so the
    # warning flags patterns that are valid again under newer standards.
    # C++-only flag: GCC warns when it is passed on a C compile, hence
    # add_cxx_build_flag. Skipped for host builds, where the compiler may be
    # clang, which does not know this GCC option.
    if not CORE.is_host:
        cg.add_cxx_build_flag("-Wno-volatile")
    if config[CONF_DEBUG_SCHEDULER]:
        cg.add_define("ESPHOME_DEBUG_SCHEDULER")
    if config[CONF_SUSPEND_LOOP]:
        cg.add_define("ESPHOME_SUSPEND_LOOP")
    cg.add_optional(cg.App.set_loop_interval, config.get(CONF_LOOP_INTERVAL))

    if CORE.using_arduino:
        CORE.add_job(add_arduino_global_workaround)

    if config[CONF_INCLUDES]:
        system_includes, other_includes = _sort_includes_by_type(config[CONF_INCLUDES])
        # <...> includes should be at the start
        for include in system_includes:
            cg.add_global(cg.RawStatement(f"#include {include}"), prepend=True)
        # Other includes should be at the end
        CORE.add_job(add_includes, other_includes, False)

    if config[CONF_INCLUDES_C]:
        system_includes, other_includes = _sort_includes_by_type(
            config[CONF_INCLUDES_C]
        )
        # <...> includes should be at the start
        for include in system_includes:
            cg.add_global(
                cg.RawStatement(f'extern "C" {{\n  #include {include}\n}}'),
                prepend=True,
            )
        # Other includes should be at the end
        CORE.add_job(add_includes, other_includes, True)

    if project_conf := config.get(CONF_PROJECT):
        cg.add_define("ESPHOME_PROJECT_NAME", project_conf[CONF_NAME])
        cg.add_define("ESPHOME_PROJECT_VERSION", project_conf[CONF_VERSION])
        cg.add_define("ESPHOME_PROJECT_VERSION_30", project_conf[CONF_VERSION][:29])
        for conf in project_conf.get(CONF_ON_UPDATE, []):
            await automation.build_component_automation(
                conf,
                ProjectUpdateCallback,
                args=[(cg.std_string, "version")],
            )

    if config[CONF_PLATFORMIO_OPTIONS]:
        CORE.add_job(_add_platformio_options, config[CONF_PLATFORMIO_OPTIONS])

    if config[CONF_BUILD_FLAGS]:
        CORE.add_job(_add_build_flags, config[CONF_BUILD_FLAGS])

    if config[CONF_ENVIRONMENT_VARIABLES]:
        CORE.add_job(_add_environment_variables, config[CONF_ENVIRONMENT_VARIABLES])

    # Process areas
    all_areas: list[dict[str, str | core.ID]] = []
    if CONF_AREA in config:
        all_areas.append(config[CONF_AREA])
    all_areas.extend(config[CONF_AREAS])

    if all_areas:
        cg.add_define("USE_AREAS")

        for area_conf in all_areas:
            area_id: core.ID = area_conf[CONF_ID]
            area_id_hash: int = fnv1a_32bit_hash(area_id.id)
            area_name: str = area_conf[CONF_NAME]

            area_var = cg.new_Pvariable(area_id)
            cg.add(area_var.set_area_id(area_id_hash))
            cg.add(area_var.set_name(area_name))
            app_lists.add_to_list("AREA", area_var)

    # Process devices
    devices: list[dict[str, str | core.ID]] = config[CONF_DEVICES]
    if not devices:
        return

    cg.add_define("USE_DEVICES")

    # When every device shares one relation the getter returns it as a constant,
    # so only a mix of relations needs a per-device field
    relations: set[str] = {dev_conf[CONF_RELATION] for dev_conf in devices}
    mixed_relations: bool = len(relations) > 1
    if mixed_relations:
        cg.add_define("USE_DEVICE_RELATION")
    elif (shared_define := SHARED_DEVICE_RELATION_DEFINES[relations.pop()]) is not None:
        cg.add_define(shared_define)

    # Process each device
    for dev_conf in devices:
        device_id: core.ID = dev_conf[CONF_ID]
        device_id_hash = fnv1a_32bit_hash(device_id.id)
        device_name: str = dev_conf[CONF_NAME]

        dev = cg.new_Pvariable(device_id)
        cg.add(dev.set_device_id(device_id_hash))
        cg.add(dev.set_name(device_name))

        # Set area if specified
        if CONF_AREA_ID in dev_conf:
            area_id: core.ID = dev_conf[CONF_AREA_ID]
            area_id_hash = fnv1a_32bit_hash(area_id.id)
            cg.add(dev.set_area_id(area_id_hash))

        # The field only exists for a mix of relations, and starts as VIA
        if (
            mixed_relations
            and (relation := dev_conf[CONF_RELATION]) != DEFAULT_DEVICE_RELATION
        ):
            cg.add(dev.set_relation(relation))

        app_lists.add_to_list("DEVICE", dev)


# Platform-specific source files for core
_filter_platform_sources = filter_source_files_from_platform(
    {
        "static_task.cpp": {
            PlatformFramework.ESP32_ARDUINO,
            PlatformFramework.ESP32_IDF,
        },
        "main_task.c": {
            PlatformFramework.ESP32_ARDUINO,
            PlatformFramework.ESP32_IDF,
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
        "lwip_fast_select.c": {
            PlatformFramework.ESP32_ARDUINO,
            PlatformFramework.ESP32_IDF,
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
        "time_64.cpp": {
            PlatformFramework.ESP8266_ARDUINO,
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
        # Per-platform wake implementations — wake.h dispatches to exactly one of
        # these based on USE_*, so the others can be skipped at the source level
        # too. Header files next to each .cpp are always copied (the dispatcher
        # #include's them) but compile to empty TUs on the wrong platform anyway.
        "wake/wake_freertos.cpp": {
            PlatformFramework.ESP32_ARDUINO,
            PlatformFramework.ESP32_IDF,
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
        "wake/wake_esp8266.cpp": {
            PlatformFramework.ESP8266_ARDUINO,
        },
        "wake/wake_rp2.cpp": {
            PlatformFramework.RP2_ARDUINO,
        },
        "wake/wake_host.cpp": {
            PlatformFramework.HOST_NATIVE,
        },
        "wake/wake_zephyr.cpp": {
            PlatformFramework.NRF52_ZEPHYR,
            PlatformFramework.STM32_ZEPHYR,
        },
        # Note: lock_free_queue.h and event_pool.h are header files and don't need to be filtered
        # as they are only included when needed by the preprocessor
    }
)

# util.cpp holds only the out-of-line MQTT connectivity helpers; without
# USE_MQTT the header provides inline stubs and the file must not compile.
# line_reader.cpp compiles only for components that opt in with USE_LINE_READER.
_filter_define_sources = filter_source_files_from_defines(
    {"util.cpp": "USE_MQTT", "line_reader.cpp": "USE_LINE_READER"}
)


def FILTER_SOURCE_FILES() -> list[str]:
    return _filter_platform_sources() + _filter_define_sources()

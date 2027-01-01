"""tsdb - ESPHome data-logging hub on the esp_tsdb engine."""

import math
import re

from esphome import automation
import esphome.codegen as cg
from esphome.components import filesystem, sensor, web_server_base, web_server_idf
from esphome.components.const import CONF_COLUMNS
from esphome.components.esp32 import (
    VARIANT_ESP32,
    VARIANT_ESP32C3,
    VARIANT_ESP32C6,
    VARIANT_ESP32H2,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    add_idf_component,
    only_on_variant,
)
from esphome.components.filesystem import (
    CONF_FILESYSTEM_ID,
    request_vfs_handles,
    require_vfs_path,
)
from esphome.components.time import RealTimeClock
from esphome.components.web_server_base import CONF_WEB_SERVER_BASE_ID
import esphome.config_validation as cv
from esphome.const import (
    CONF_FILE,
    CONF_ID,
    CONF_NAME,
    CONF_OFFSET,
    CONF_PLATFORM,
    CONF_SENSOR,
    CONF_TIME,
    CONF_TIME_ID,
    Framework,
)
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.types import ConfigType

AUTO_LOAD = ["sensor"]
CODEOWNERS = ["@nliaudat"]
DEPENDENCIES = ["esp32", "filesystem"]
DOMAIN = "tsdb"

tsdb_ns = cg.esphome_ns.namespace("tsdb")
TsdbComponent = tsdb_ns.class_("TsdbComponent", cg.PollingComponent)

tsdbmath_ns = tsdb_ns.namespace("tsdbmath")
MissingPolicy = tsdbmath_ns.enum("MissingPolicy")
MemoryMode = tsdbmath_ns.enum("MemoryMode")

ESP_TSDB_COMPONENT = "zakery292/esp_tsdb"
ESP_TSDB_VERSION = "2.4.4"

# Managed IDF components the C++ needs; esphome/idf_component.yml declares the same pins.
IDF_COMPONENTS = {ESP_TSDB_COMPONENT: ESP_TSDB_VERSION}

TSDB_MAX_BASE_PARAMS = 16
TSDB_MAX_NAME_LENGTH = 31
# The engine's on-disk block size, its offset inside the buffer pool (read block,
# write cache, then the query block), and the in-memory block the pool hands out.
# Mirrors tsdbmath::BLOCK_SIZE and tsdbmath::BLOCK_IN_MEMORY_BYTES; keep in step.
TSDB_BLOCK_BYTES = 1024
TSDB_BLOCK_IN_MEMORY_BYTES = 1376
TSDB_QUERY_BLOCK_OFFSET = 2 * TSDB_BLOCK_BYTES
TSDB_POOL_BLOCKS = (0, TSDB_BLOCK_BYTES, TSDB_QUERY_BLOCK_OFFSET)
# Smallest page that holds every block of the pool inside one page.
TSDB_DEFAULT_PAGE_SIZE = 4 * TSDB_BLOCK_BYTES
MIN_FILE_SIZE = 4096
# The database, plus the files the engine and the component open beside it.
OPEN_FILES = 3
# tsdb.cpp builds paths in a 128-byte buffer: the limit is bytes, not characters.
FILE_NAME_MAX_BYTES = 64

CONF_RECREATE_ON_SCHEMA_CHANGE = "recreate_on_schema_change"
CONF_MAX_FILE_SIZE = "max_file_size"
CONF_INDEX_STRIDE = "index_stride"
CONF_BUFFER_POOL_SIZE = "buffer_pool_size"
CONF_MEMORY = "memory"
CONF_PAGED_ALLOCATION = "paged_allocation"
CONF_PAGE_SIZE = "page_size"
CONF_SYNC_INTERVAL = "sync_interval"
CONF_MIN_FREE_BYTES = "min_free_bytes"
CONF_REQUIRE_TIME = "require_time"
CONF_ON_MISSING = "on_missing"
CONF_SCALE_FACTOR = "scale_factor"
CONF_AGGREGATE_WINDOW = "aggregate_window"
CONF_AGGREGATE_INTERVAL = "aggregate_interval"
# The aggregates a sensor column can ask for.
CONF_AVERAGE = "average"
CONF_MIN = "min"
CONF_MAX = "max"
AGGREGATE_KEYS = (CONF_AVERAGE, CONF_MIN, CONF_MAX)
CONF_DUMP_ROWS = "dump_rows"
CONF_WEB_EXPORT = "web_export"
CONF_TSDB_ID = "tsdb_id"

MEMORY_MODES = MemoryMode.options("internal", "psram", "auto", prefix="MEMORY_")
MISSING_POLICIES = MissingPolicy.options("skip", "hold", "sentinel", prefix="MISSING_")

_SIZE_UNITS = {
    "": 1,
    "b": 1,
    "kb": 1024,
    "kib": 1024,
    "mb": 1024 * 1024,
    "mib": 1024 * 1024,
}
_SIZE_PATTERN = re.compile(r"^([0-9]+(?:\.[0-9]+)?)\s*([A-Za-z]*)$")
_SIZE_HINT = " (use e.g. 512KB, 2MB or 524288)"


def _validate_size(value: object, *, allow_zero: bool = False) -> int:
    """Accept 512KB, 2MB, 0x40000 or a plain byte count."""
    if isinstance(value, bool):
        raise cv.Invalid(f"'{value}' is not a size{_SIZE_HINT}")
    if isinstance(value, int):
        bytes_ = value
    else:
        text = str(value).strip()
        if text.lower().startswith("0x"):
            try:
                bytes_ = int(text, 16)
            except ValueError as err:
                raise cv.Invalid(f"'{value}' is not a size{_SIZE_HINT}") from err
        else:
            match = _SIZE_PATTERN.match(text)
            factor = _SIZE_UNITS.get(match.group(2).lower()) if match else None
            if match is None:
                raise cv.Invalid(f"'{value}' is not a size{_SIZE_HINT}")
            if factor is None:
                raise cv.Invalid(f"unknown unit '{match.group(2)}' in '{value}'")
            scaled = float(match.group(1)) * factor
            if not scaled.is_integer():
                raise cv.Invalid(f"'{value}' is not a whole number of bytes")
            bytes_ = int(scaled)
    if bytes_ < 0 or (bytes_ == 0 and not allow_zero):
        raise cv.Invalid(f"'{value}' must be a positive size")
    if bytes_ > 0xFFFFFFFF:  # the C++ setters take uint32_t
        raise cv.Invalid(f"'{value}' is larger than 4GB")
    return bytes_


def _validate_file_name(value: str) -> str:
    if "/" in value or "\\" in value:
        raise cv.Invalid(f"file must be a plain file name, got '{value}'")
    # tsdb.cpp builds the path in a fixed buffer, so the limit is bytes, not characters.
    if len(value.encode()) > FILE_NAME_MAX_BYTES:
        raise cv.Invalid(f"file is longer than {FILE_NAME_MAX_BYTES} bytes: '{value}'")
    return value


def _validate_column_name(value: str) -> str:
    # The name is written into the CSV header, so a separator or a line break would
    # split it into extra columns the records do not have.
    if any(character in value for character in ',"\n\r'):
        raise cv.Invalid(
            "column name must not contain a comma, a double quote or a line break"
        )
    return value


def _validate_min_free_bytes(value: object) -> int:
    return _validate_size(value, allow_zero=True)


def _validate_buffer_pool_size(value: object) -> int:
    bytes_ = _validate_size(value)
    # The engine slices the pool into a read block, a write cache and a query block, each
    # a full in-memory block, so a smaller pool leaves them outside it and every read,
    # write and query has to allocate one.
    minimum = TSDB_QUERY_BLOCK_OFFSET + TSDB_BLOCK_IN_MEMORY_BYTES
    if bytes_ <= minimum:
        raise cv.Invalid(
            f"buffer_pool_size must be larger than {minimum} bytes: the engine needs a "
            f"{TSDB_BLOCK_IN_MEMORY_BYTES}-byte read block, write cache and query block"
        )
    return bytes_


def _validate_page_geometry(config: ConfigType) -> None:
    if not config.get(CONF_PAGED_ALLOCATION, False):
        return
    page = config.get(CONF_PAGE_SIZE, TSDB_DEFAULT_PAGE_SIZE)
    # Every pool block has to stay inside one page, otherwise the engine allocates and
    # frees a fallback buffer for each read, write, aggregate and CSV query.
    for offset in TSDB_POOL_BLOCKS:
        if offset % page + TSDB_BLOCK_IN_MEMORY_BYTES > page:
            raise cv.Invalid(
                f"page_size {page} splits an engine block across pages: use a page of "
                f"{TSDB_DEFAULT_PAGE_SIZE} bytes or more, or turn paged_allocation off"
            )


def _require_psram_component(mode: str) -> str:
    if mode == "psram":
        return cv.requires_component("psram")(mode)
    return mode


# Composed, so the language schema dumper sees the choices.
_validate_memory = cv.All(
    cv.one_of(*MEMORY_MODES, lower=True), _require_psram_component
)


def _validate_config(config: ConfigType) -> ConfigType:
    columns = config[CONF_COLUMNS]
    names = [column[CONF_NAME] for column in columns]
    if duplicates := sorted({name for name in names if names.count(name) > 1}):
        raise cv.Invalid(f"duplicate column name(s): {', '.join(duplicates)}")
    for column in columns:
        name = column[CONF_NAME]
        if len(name.encode()) > TSDB_MAX_NAME_LENGTH:  # the engine stores bytes
            raise cv.Invalid(f"'{name}': longer than {TSDB_MAX_NAME_LENGTH} bytes")
        scale = column[CONF_SCALE_FACTOR]
        # YAML `.nan`/`.inf` pass cv.float_ and reach the int16 cast as UB, or as the literal `inff`.
        if not math.isfinite(scale):
            raise cv.Invalid(f"'{name}': scale_factor must be a finite number")
        if scale == 0:
            raise cv.Invalid(f"'{name}': scale_factor must not be 0")
        if not math.isfinite(column[CONF_OFFSET]):
            raise cv.Invalid(f"'{name}': offset must be a finite number")
    # Capacity is derived from this budget at boot; too small a one holds no record.
    if config[CONF_MAX_FILE_SIZE] < MIN_FILE_SIZE:
        raise cv.Invalid("max_file_size must be at least 4KB")
    _validate_page_geometry(config)
    return config


def _require_plain_http(config: ConfigType) -> ConfigType:
    # AsyncStreamResponse answers 501 on an HTTPS server.
    web_server_idf.require_plain_http(DOMAIN)
    return config


WEB_EXPORT_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(
                web_server_base.WebServerBase
            ),
        }
    ),
    cv.requires_component("web_server"),
    _require_plain_http,
)

COLUMN_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_SENSOR): cv.use_id(sensor.Sensor),
        cv.Required(CONF_NAME): cv.All(
            cv.string_strict,
            cv.Length(min=1, max=TSDB_MAX_NAME_LENGTH),
            _validate_column_name,
        ),
        cv.Optional(CONF_SCALE_FACTOR, default=1.0): cv.float_,
        cv.Optional(CONF_OFFSET, default=0.0): cv.float_,
    }
)

# Both are kept in a uint32. Zero is allowed: it disables the aggregates.
_validate_aggregate_window = cv.All(
    cv.positive_time_period_seconds,
    cv.Range(max=cv.TimePeriod(seconds=0xFFFFFFFF)),
)
_validate_aggregate_interval = cv.All(
    cv.positive_time_period_milliseconds,
    cv.Range(max=cv.TimePeriod(milliseconds=0xFFFFFFFF)),
)

CONFIG_SCHEMA = cv.All(
    cv.only_on_esp32,
    # The engines are ESP-IDF components from the registry and the component is
    # built and tested with esp-idf only; arduino-esp32 is not exercised.
    cv.only_with_framework(Framework.ESP_IDF),
    # The pinned esp_tsdb release declares targets ESP32, S2, S3, C3, C6, H2 and P4;
    # any other variant would pass validation and then fail dependency resolution.
    only_on_variant(
        supported=[
            VARIANT_ESP32,
            VARIANT_ESP32S2,
            VARIANT_ESP32S3,
            VARIANT_ESP32C3,
            VARIANT_ESP32C6,
            VARIANT_ESP32H2,
            VARIANT_ESP32P4,
        ],
        msg_prefix="tsdb",
    ),
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(TsdbComponent),
            cv.Optional(CONF_FILE, default="history.tsdb"): cv.All(
                cv.string_strict, cv.Length(min=1), _validate_file_name
            ),
            cv.Optional(CONF_RECREATE_ON_SCHEMA_CHANGE, default=False): cv.boolean,
            cv.Optional(CONF_MAX_FILE_SIZE, default="224KB"): _validate_size,
            cv.Optional(CONF_INDEX_STRIDE, default=380): cv.int_range(
                min=1, max=100000
            ),
            cv.Optional(CONF_BUFFER_POOL_SIZE, default="4KB"): cv.All(
                cv.string, _validate_buffer_pool_size, cv.Range(max=256 * 1024)
            ),
            cv.Optional(CONF_MEMORY, default="auto"): _validate_memory,
            cv.Optional(CONF_PAGED_ALLOCATION, default=False): cv.boolean,
            cv.Optional(CONF_PAGE_SIZE, default=TSDB_DEFAULT_PAGE_SIZE): cv.All(
                cv.string,
                _validate_size,
                cv.Range(min=TSDB_BLOCK_BYTES, max=64 * 1024),
            ),
            cv.Optional(CONF_SYNC_INTERVAL, default="15min"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(max=cv.TimePeriod(milliseconds=0xFFFFFFFF)),
            ),
            cv.Optional(CONF_MIN_FREE_BYTES, default="32KB"): cv.All(
                cv.string, _validate_min_free_bytes
            ),
            cv.Optional(CONF_REQUIRE_TIME, default=True): cv.boolean,
            cv.Optional(CONF_TIME_ID): cv.use_id(RealTimeClock),
            cv.Optional(CONF_ON_MISSING, default="skip"): cv.one_of(
                *MISSING_POLICIES, lower=True
            ),
            cv.Optional(
                CONF_AGGREGATE_WINDOW, default="1h"
            ): _validate_aggregate_window,
            cv.Optional(
                CONF_AGGREGATE_INTERVAL, default="5min"
            ): _validate_aggregate_interval,
            # No default: setting it also compiles the dump in for lambda users.
            cv.Optional(CONF_DUMP_ROWS): cv.int_range(min=1, max=1000),
            # Opt-in: serves the whole history at /history.csv.
            cv.Optional(CONF_WEB_EXPORT): WEB_EXPORT_SCHEMA,
            cv.Required(CONF_COLUMNS): cv.All(
                cv.ensure_list(COLUMN_SCHEMA),
                cv.Length(min=1, max=TSDB_MAX_BASE_PARAMS),
            ),
        }
    )
    .extend(filesystem.FILESYSTEM_ID_SCHEMA)
    .extend(cv.polling_component_schema("60s")),
    _validate_config,
)

# Actions target the hub by id: `tsdb.flush: tsdb1`.
TSDB_ACTION_SCHEMA = cv.Schema({cv.Required(CONF_ID): cv.use_id(TsdbComponent)})

automation.register_apply_action(
    "tsdb.flush", TSDB_ACTION_SCHEMA, automation.ApplyCall("request_flush()")
)
automation.register_apply_action(
    "tsdb.dump", TSDB_ACTION_SCHEMA, automation.ApplyCall("request_dump()")
)
automation.register_apply_action(
    "tsdb.clear", TSDB_ACTION_SCHEMA, automation.ApplyCall("request_clear()")
)


def _final_validate(config: ConfigType) -> None:
    # The engine reads and writes through the C library.
    require_vfs_path(config[CONF_FILESYSTEM_ID])
    if CONF_WEB_EXPORT in config:
        web_server_base.add_httpd_clients(1, DOMAIN)
    if (
        not config[CONF_REQUIRE_TIME]
        or CONF_TIME_ID in config
        or CONF_TIME in fv.full_config.get()
    ):
        return
    raise cv.Invalid(
        "require_time needs a time source: add a time component or set require_time: false"
    )


FINAL_VALIDATE_SCHEMA = _final_validate


def _contains_key(node: object, key: str) -> bool:
    """Whether the validated configuration holds `key` anywhere, as an action name does."""
    if isinstance(node, dict):
        return key in node or any(_contains_key(value, key) for value in node.values())
    if isinstance(node, list):
        return any(_contains_key(item, key) for item in node)
    return False


def _uses_aggregates() -> bool:
    """Whether a tsdb sensor platform asks for an average, minimum or maximum."""
    return any(
        key in column
        for entry in CORE.config.get(CONF_SENSOR, [])
        if entry.get(CONF_PLATFORM) == DOMAIN
        for column in entry.get(CONF_COLUMNS, [])
        for key in AGGREGATE_KEYS
    )


async def to_code(config: ConfigType) -> None:
    for name, ref in IDF_COMPONENTS.items():
        add_idf_component(name=name, ref=ref)
    request_vfs_handles(config[CONF_FILESYSTEM_ID], files=OPEN_FILES)

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    cg.add(var.set_file(config[CONF_FILE]))
    cg.add(var.set_filesystem(await cg.get_variable(config[CONF_FILESYSTEM_ID])))
    cg.add(var.set_recreate_on_schema_change(config[CONF_RECREATE_ON_SCHEMA_CHANGE]))
    cg.add(var.set_max_file_size(config[CONF_MAX_FILE_SIZE]))
    cg.add(var.set_index_stride(config[CONF_INDEX_STRIDE]))
    cg.add(var.set_buffer_pool_size(config[CONF_BUFFER_POOL_SIZE]))
    cg.add(var.set_memory_mode(MEMORY_MODES[config[CONF_MEMORY]]))
    cg.add(var.set_paged_allocation(config[CONF_PAGED_ALLOCATION]))
    cg.add(var.set_page_size(config[CONF_PAGE_SIZE]))
    cg.add(var.set_sync_interval(config[CONF_SYNC_INTERVAL]))
    cg.add(var.set_min_free_bytes(config[CONF_MIN_FREE_BYTES]))
    cg.add(var.set_require_time(config[CONF_REQUIRE_TIME]))
    cg.add(var.set_missing_policy(MISSING_POLICIES[config[CONF_ON_MISSING]]))
    if _uses_aggregates():
        cg.add_define("USE_TSDB_AGGREGATES")
        cg.add(var.set_aggregate_window(config[CONF_AGGREGATE_WINDOW]))
        cg.add(var.set_aggregate_interval(config[CONF_AGGREGATE_INTERVAL]))
    if CONF_DUMP_ROWS in config or _contains_key(CORE.config, "tsdb.dump"):
        cg.add_define("USE_TSDB_DUMP")
        if (dump_rows := config.get(CONF_DUMP_ROWS)) is not None:
            cg.add(var.set_dump_rows(dump_rows))
    if CONF_TIME_ID in config:
        cg.add(var.set_time_source(await cg.get_variable(config[CONF_TIME_ID])))

    if (web_export := config.get(CONF_WEB_EXPORT)) is not None:
        cg.add_define("USE_TSDB_WEB_EXPORT")
        base = await cg.get_variable(web_export[CONF_WEB_SERVER_BASE_ID])
        cg.add(var.set_web_server_base(base))

    cg.add_define("TSDB_COLUMN_COUNT", len(config[CONF_COLUMNS]))
    for index, column in enumerate(config[CONF_COLUMNS]):
        # add_column() takes doubles: a plain float becomes a `1.0f` literal, which
        # underflows or overflows the scales the config accepts.
        scale = cg.RawExpression(repr(column[CONF_SCALE_FACTOR]))
        offset = cg.RawExpression(repr(column[CONF_OFFSET]))
        cg.add(var.add_column(column[CONF_NAME], scale, offset))
        cg.add(var.set_column_source(index, await cg.get_variable(column[CONF_SENSOR])))

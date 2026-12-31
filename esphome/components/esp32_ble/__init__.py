from collections.abc import Callable, MutableMapping
from dataclasses import dataclass
from enum import Enum
import logging
from typing import Any

from esphome import automation
import esphome.codegen as cg
from esphome.components import psram

# bt_uuid validation lives in the platform-neutral ble_device_base; re-exported
# here for backward compatibility.
from esphome.components.ble_device_base import (  # noqa: F401  # pylint: disable=unused-import
    BT_UUID16_FORMAT as bt_uuid16_format,
    BT_UUID32_FORMAT as bt_uuid32_format,
    BT_UUID128_FORMAT as bt_uuid128_format,
    bt_uuid,
)
from esphome.components.const import CONF_USE_PSRAM
from esphome.components.esp32 import (
    ROM_SSCANF_VARIANTS,
    add_idf_sdkconfig_option,
    add_src_cmake,
    ble_feature_sets,
    const,
    get_esp32_variant,
    idf_private_headers_cmake,
    idf_private_headers_supported,
    idf_version,
    picolibc_task_stack_trim,
    request_bluetooth,
    set_idf_sdkconfig_default,
    set_idf_task_stack_default,
    uses_riscv_picolibc,
)
from esphome.components.esp32.const import (
    VARIANT_ESP32,
    VARIANT_ESP32C2,
    VARIANT_ESP32C3,
    VARIANT_ESP32C5,
    VARIANT_ESP32C6,
    VARIANT_ESP32C61,
    VARIANT_ESP32H2,
    VARIANT_ESP32H21,
    VARIANT_ESP32S3,
)
from esphome.components.esp32_hosted import DOMAIN as ESP32_HOSTED_DOMAIN
from esphome.components.psram import DOMAIN as PSRAM_DOMAIN
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_ENABLE_ON_BOOT,
    CONF_ESPHOME,
    CONF_ID,
    CONF_MAX_CONNECTIONS,
    CONF_NAME,
    CONF_NAME_ADD_MAC_SUFFIX,
)
from esphome.core import (
    CORE,
    CoroPriority,
    Define,
    EsphomeError,
    core_data_accessor,
    coroutine_with_priority,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

# ble_uuid.h builds on the neutral ESPBTUUID; the task watchdog is raised while BLE is torn down
AUTO_LOAD = ["ble_device_base", "watchdog"]
DEPENDENCIES = ["esp32"]
CODEOWNERS = ["@jesserockz", "@Rapsssito", "@bdraco"]
DOMAIN = "esp32_ble"

_LOGGER = logging.getLogger(__name__)


class BTLoggers(Enum):
    """Bluetooth logger categories available in ESP-IDF.

    Each logger controls debug output for a specific Bluetooth subsystem.
    The value is the ESP-IDF sdkconfig option name for controlling the log level.
    """

    # Core Stack Layers
    HCI = "CONFIG_BT_LOG_HCI_TRACE_LEVEL"
    """Host Controller Interface - Low-level interface between host and controller"""

    BTM = "CONFIG_BT_LOG_BTM_TRACE_LEVEL"
    """Bluetooth Manager - Core device control, connections, and security"""

    L2CAP = "CONFIG_BT_LOG_L2CAP_TRACE_LEVEL"
    """Logical Link Control and Adaptation Protocol - Connection multiplexing"""

    RFCOMM = "CONFIG_BT_LOG_RFCOMM_TRACE_LEVEL"
    """Serial port emulation over Bluetooth (Classic only)"""

    SDP = "CONFIG_BT_LOG_SDP_TRACE_LEVEL"
    """Service Discovery Protocol - Service discovery (Classic only)"""

    GAP = "CONFIG_BT_LOG_GAP_TRACE_LEVEL"
    """Generic Access Profile - Device discovery and connections"""

    # Network Protocols
    BNEP = "CONFIG_BT_LOG_BNEP_TRACE_LEVEL"
    """Bluetooth Network Encapsulation Protocol - IP over Bluetooth"""

    PAN = "CONFIG_BT_LOG_PAN_TRACE_LEVEL"
    """Personal Area Networking - Ethernet over Bluetooth"""

    # Audio/Video Profiles (Classic Bluetooth)
    A2D = "CONFIG_BT_LOG_A2D_TRACE_LEVEL"
    """Advanced Audio Distribution - A2DP audio streaming"""

    AVDT = "CONFIG_BT_LOG_AVDT_TRACE_LEVEL"
    """Audio/Video Distribution Transport - A2DP transport protocol"""

    AVCT = "CONFIG_BT_LOG_AVCT_TRACE_LEVEL"
    """Audio/Video Control Transport - AVRCP transport protocol"""

    AVRC = "CONFIG_BT_LOG_AVRC_TRACE_LEVEL"
    """Audio/Video Remote Control - Media playback control"""

    # Security
    SMP = "CONFIG_BT_LOG_SMP_TRACE_LEVEL"
    """Security Manager Protocol - BLE pairing and encryption"""

    # Application Layer
    BTIF = "CONFIG_BT_LOG_BTIF_TRACE_LEVEL"
    """Bluetooth Interface - Application interface layer"""

    BTC = "CONFIG_BT_LOG_BTC_TRACE_LEVEL"
    """Bluetooth Common - Task handling and coordination"""

    # BLE Specific
    BLE_SCAN = "CONFIG_BT_LOG_BLE_SCAN_TRACE_LEVEL"
    """BLE scanning operations"""

    GATT = "CONFIG_BT_LOG_GATT_TRACE_LEVEL"
    """Generic Attribute Profile - BLE data exchange protocol"""

    # Other Profiles
    MCA = "CONFIG_BT_LOG_MCA_TRACE_LEVEL"
    """Multi-Channel Adaptation - Health device profile"""

    HID = "CONFIG_BT_LOG_HID_TRACE_LEVEL"
    """Human Interface Device - Keyboards, mice, controllers"""

    APPL = "CONFIG_BT_LOG_APPL_TRACE_LEVEL"
    """Application layer logging"""

    OSI = "CONFIG_BT_LOG_OSI_TRACE_LEVEL"
    """OS abstraction layer - Threading, memory, timers"""

    BLUFI = "CONFIG_BT_LOG_BLUFI_TRACE_LEVEL"
    """ESP32 WiFi provisioning over Bluetooth"""


# Key for storing required loggers in CORE.data
ESP32_BLE_REQUIRED_LOGGERS_KEY = "esp32_ble_required_loggers"


_get_required_loggers = core_data_accessor(
    ESP32_BLE_REQUIRED_LOGGERS_KEY, set[BTLoggers]
)


# The controller's scan duplicate filter: ESPHome never turns filtering on, so its cache (IDF
# default 100 entries) only takes RAM. 10 is the smallest the Kconfig allows; turning the option
# off instead falls back to a 20-entry cache.
SCAN_DUPLICATE_CACHE_SIZE_OPTION = {
    VARIANT_ESP32: "CONFIG_BTDM_SCAN_DUPL_CACHE_SIZE",
    VARIANT_ESP32C3: "CONFIG_BT_CTRL_SCAN_DUPL_CACHE_SIZE",
    VARIANT_ESP32S3: "CONFIG_BT_CTRL_SCAN_DUPL_CACHE_SIZE",
}
MIN_SCAN_DUPLICATE_CACHE_SIZE = 10
MAX_SCAN_DUPLICATE_CACHE_SIZE = 1000  # Kconfig range 10-1000


@dataclass
class ScanDuplicateCache:
    size: int = MIN_SCAN_DUPLICATE_CACHE_SIZE
    written: bool = False


def _get_scan_duplicate_cache() -> ScanDuplicateCache:
    # CORE.data[DOMAIN] is already a dict, shared with the connection slot list
    return CORE.data.setdefault(DOMAIN, {}).setdefault(
        "scan_duplicate_cache", ScanDuplicateCache()
    )


def request_scan_duplicate_cache_size(size: int) -> None:
    """Keep room for ``size`` devices in the controller's scan duplicate filter.

    For components that scan with duplicate filtering on. Call it from to_code; the largest
    request wins, and a CONFIG_*_SCAN_DUPL_CACHE_SIZE in sdkconfig_options overrides it.
    """
    if size > MAX_SCAN_DUPLICATE_CACHE_SIZE:
        raise ValueError(
            f"request_scan_duplicate_cache_size() got {size}; the controller allows at most "
            f"{MAX_SCAN_DUPLICATE_CACHE_SIZE}"
        )
    cache = _get_scan_duplicate_cache()
    if cache.written:
        raise ValueError(
            "request_scan_duplicate_cache_size() called after the cache size was "
            "written; call it from to_code"
        )
    cache.size = max(cache.size, size)


@coroutine_with_priority(CoroPriority.FINAL)
async def _set_scan_duplicate_cache_size() -> None:
    cache = _get_scan_duplicate_cache()
    cache.written = True
    if (
        option := SCAN_DUPLICATE_CACHE_SIZE_OPTION.get(get_esp32_variant())
    ) is not None:
        set_idf_sdkconfig_default(option, cache.size)


# Handler slot counters sizing the StaticCallbackManager storage in ble.h;
# one request per register_* call below.
_request_gap_event_slot = cg.slot_counter("ESPHOME_ESP32_BLE_GAP_EVENT_HANDLER_COUNT")
_request_gap_scan_event_slot = cg.slot_counter(
    "ESPHOME_ESP32_BLE_GAP_SCAN_EVENT_HANDLER_COUNT"
)
_request_gattc_event_slot = cg.slot_counter(
    "ESPHOME_ESP32_BLE_GATTC_EVENT_HANDLER_COUNT"
)
_request_gatts_event_slot = cg.slot_counter(
    "ESPHOME_ESP32_BLE_GATTS_EVENT_HANDLER_COUNT"
)
_request_ble_status_event_slot = cg.slot_counter(
    "ESPHOME_ESP32_BLE_BLE_STATUS_EVENT_HANDLER_COUNT"
)


def _add_callback(
    parent_var: cg.MockObj,
    method: str,
    handler_var: cg.MockObj,
    params: str,
    call_args: str,
) -> None:
    """Generate a lambda callback that forwards to a handler method.

    Uses a braced scope with a local pointer variable so the generated C++
    lambda captures only that pointer, avoiding GCC warnings about capturing
    variables with static storage duration.
    """
    cg.add(
        cg.RawStatement(
            f"{{ auto *h = {handler_var}; "
            f"{parent_var}->{method}("
            f"[h]({params}) {{ h->{call_args}; }}); }}"
        )
    )


def register_gap_event_handler(parent_var: cg.MockObj, handler_var: cg.MockObj) -> None:
    """Register a GAP event handler and request a handler slot."""
    _request_gap_event_slot()
    _add_callback(
        parent_var,
        "add_gap_event_callback",
        handler_var,
        "esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param",
        "gap_event_handler(event, param)",
    )


def register_gap_scan_event_handler(
    parent_var: cg.MockObj, handler_var: cg.MockObj
) -> None:
    """Register a GAP scan event handler and request a handler slot."""
    _request_gap_scan_event_slot()
    _add_callback(
        parent_var,
        "add_gap_scan_event_callback",
        handler_var,
        "const esphome::esp32_ble::BLEScanResult &scan_result",
        "gap_scan_event_handler(scan_result)",
    )


def register_gattc_event_handler(
    parent_var: cg.MockObj, handler_var: cg.MockObj
) -> None:
    """Register a GATTc event handler and request a handler slot."""
    _request_gattc_event_slot()
    _add_callback(
        parent_var,
        "add_gattc_event_callback",
        handler_var,
        "esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if, esp_ble_gattc_cb_param_t *param",
        "gattc_event_handler(event, gattc_if, param)",
    )


def register_gatts_event_handler(
    parent_var: cg.MockObj, handler_var: cg.MockObj
) -> None:
    """Register a GATTs event handler and request a handler slot."""
    _request_gatts_event_slot()
    _add_callback(
        parent_var,
        "add_gatts_event_callback",
        handler_var,
        "esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param",
        "gatts_event_handler(event, gatts_if, param)",
    )


def register_ble_status_event_handler(
    parent_var: cg.MockObj, handler_var: cg.MockObj
) -> None:
    """Register a BLE status event handler and request a handler slot."""
    _request_ble_status_event_slot()
    _add_callback(
        parent_var,
        "add_ble_status_event_callback",
        handler_var,
        "",
        "ble_before_disabled_event_handler()",
    )


def register_bt_logger(*loggers: BTLoggers) -> None:
    """Register Bluetooth logger categories that a component needs.

    Args:
        *loggers: One or more BTLoggers enum members
    """
    required_loggers = _get_required_loggers()
    for logger in loggers:
        if not isinstance(logger, BTLoggers):
            raise TypeError(
                f"Logger must be a BTLoggers enum member, got {type(logger)}"
            )
        required_loggers.add(logger)


CONF_BLE_ID = "ble_id"
CONF_IO_CAPABILITY = "io_capability"
CONF_AUTH_REQ_MODE = "auth_req_mode"
CONF_MAX_KEY_SIZE = "max_key_size"
CONF_MIN_KEY_SIZE = "min_key_size"
CONF_ADVERTISING = "advertising"
CONF_ADVERTISING_CYCLE_TIME = "advertising_cycle_time"
CONF_DISABLE_BT_LOGS = "disable_bt_logs"
CONF_CONNECTION_TIMEOUT = "connection_timeout"
CONF_MAX_NOTIFICATIONS = "max_notifications"
CONF_CLASSIC_BT = "classic_bt"
CONF_CLASSIC_MAX_ACL_CONNECTIONS = "classic_max_acl_connections"
CONF_MAX_DISCOVERED_CHARACTERISTICS = "max_discovered_characteristics"

# BLE connection limits
# ESP-IDF CONFIG_BT_ACL_CONNECTIONS has range 1-9, default 4
# Total instances: 10 (ADV + SCAN + connections)
# - ADV only: up to 9 connections
# - SCAN only: up to 9 connections
# - ADV + SCAN: up to 8 connections
DEFAULT_MAX_CONNECTIONS = 3
IDF_MAX_CONNECTIONS = 9
CTRL_BLE_MAX_ACT_LIMIT = 10  # CONFIG_BT_CTRL_BLE_MAX_ACT range on the C3/S3 controller
# Controllers whose link limit is CONFIG_BT_LE_MAX_CONNECTIONS (the C2's maximum is already 2)
LE_MAX_CONNECTIONS_VARIANTS = frozenset(
    {
        VARIANT_ESP32C5,
        VARIANT_ESP32C6,
        VARIANT_ESP32C61,
        VARIANT_ESP32H2,
        VARIANT_ESP32H21,
    }
)

# Bluedroid task stacks. RISC-V: measured picolibc peak + at least 50 %, rounded up to 256 B;
# the Xtensa sizes leave KB unused there
BTC_TASK_STACK_SIZE = 3072  # Bluedroid's Kconfig default
RISCV_BTC_TASK_STACK_SIZE = 2816  # peak 1,824 B
TRACKER_BTU_TASK_STACK_SIZE = 8192  # Matches arduino CONFIG_BTU_TASK_STACK_SIZE
RISCV_TRACKER_BTU_TASK_STACK_SIZE = 4864  # peak 3,148 B


def tracker_btu_task_stack_kconfig() -> int:
    """CONFIG_BT_BTU_TASK_STACK_SIZE for scanning builds, less IDF's picolibc allowance."""
    size = (
        RISCV_TRACKER_BTU_TASK_STACK_SIZE
        if uses_riscv_picolibc()
        else TRACKER_BTU_TASK_STACK_SIZE
    )
    return size - picolibc_task_stack_trim()


# Connection slot tracking keys
KEY_ESP32_BLE = DOMAIN
KEY_USED_CONNECTION_SLOTS = "used_connection_slots"

# Export for use by other components (bluetooth_proxy, etc.)
__all__ = [
    "DEFAULT_MAX_CONNECTIONS",
    "IDF_MAX_CONNECTIONS",
    "KEY_ESP32_BLE",
    "KEY_USED_CONNECTION_SLOTS",
    "consume_connection_slots",
]

NO_BLUETOOTH_VARIANTS = [const.VARIANT_ESP32S2]


def _wrap_bluedroid_symbols(*symbols: str) -> None:
    """Link calls to each Bluedroid symbol to its ``__wrap_`` replacement."""
    for symbol in symbols:
        cg.add_build_flag(f"-Wl,--wrap={symbol}")
        # libsrc.a is scanned before libbt.a, so pull the wrap in explicitly
        cg.add_build_flag(f"-Wl,--undefined=__wrap_{symbol}")


def bluedroid_headers_cmake(source: str) -> str:
    """Give one esp32_ble source Bluedroid's private include dirs."""
    return idf_private_headers_cmake(
        "bt",
        f"esp32_ble/{source}",
        "USE_ESP32_BLE_BLUEDROID_HEADERS",
    )


esp32_ble_ns = cg.esphome_ns.namespace("esp32_ble")
ESP32BLE = esp32_ble_ns.class_("ESP32BLE", cg.Component)

IoCapability = esp32_ble_ns.enum("IoCapability")
IO_CAPABILITY = {
    "none": IoCapability.IO_CAP_NONE,
    "keyboard_only": IoCapability.IO_CAP_IN,
    "keyboard_display": IoCapability.IO_CAP_KBDISP,
    "display_only": IoCapability.IO_CAP_OUT,
    "display_yes_no": IoCapability.IO_CAP_IO,
}

AuthReqMode = esp32_ble_ns.enum("AuthReqMode")
AUTH_REQ_MODE = AuthReqMode.options(
    "no_bond",
    "bond",
    "mitm",
    "bond_mitm",
    "sc_only",
    "sc_bond",
    "sc_mitm",
    "sc_mitm_bond",
    prefix="AUTH_REQ_",
)

esp_power_level_t = cg.global_ns.enum("esp_power_level_t")

TX_POWER_LEVELS = {
    -12: esp_power_level_t.ESP_PWR_LVL_N12,
    -9: esp_power_level_t.ESP_PWR_LVL_N9,
    -6: esp_power_level_t.ESP_PWR_LVL_N6,
    -3: esp_power_level_t.ESP_PWR_LVL_N3,
    0: esp_power_level_t.ESP_PWR_LVL_N0,
    3: esp_power_level_t.ESP_PWR_LVL_P3,
    6: esp_power_level_t.ESP_PWR_LVL_P6,
    9: esp_power_level_t.ESP_PWR_LVL_P9,
}

# The C++ name buffer holds 20 bytes
NAME_MAX_BYTES = 20
MAC_SUFFIX_BYTES = len("-AABBCC")

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(ESP32BLE),
        cv.Optional(CONF_NAME): cv.All(cv.string, cv.ByteLength(max=NAME_MAX_BYTES)),
        cv.Optional(CONF_IO_CAPABILITY, default="none"): cv.enum(
            IO_CAPABILITY, lower=True
        ),
        # note: no defaults so we can action them not being present
        cv.Optional(CONF_AUTH_REQ_MODE): cv.enum(AUTH_REQ_MODE, lower=True),
        cv.Optional(CONF_MAX_KEY_SIZE): cv.int_range(min=7, max=16),
        cv.Optional(CONF_MIN_KEY_SIZE): cv.int_range(min=7, max=16),
        cv.Optional(CONF_ENABLE_ON_BOOT, default=True): cv.boolean,
        cv.Optional(CONF_ADVERTISING, default=False): cv.boolean,
        cv.Optional(
            CONF_ADVERTISING_CYCLE_TIME, default="10s"
        ): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_DISABLE_BT_LOGS, default=True): cv.boolean,
        cv.Optional(CONF_CONNECTION_TIMEOUT, default="20s"): cv.time_period_range(
            cv.positive_time_period_seconds, min="10s", max="180s"
        ),
        cv.Optional(CONF_MAX_NOTIFICATIONS, default=12): cv.All(
            cv.positive_int,
            cv.Range(min=1, max=64),
        ),
        cv.Optional(CONF_CLASSIC_BT, default=False): cv.boolean,
        cv.Optional(CONF_CLASSIC_MAX_ACL_CONNECTIONS): cv.int_range(min=1, max=7),
        cv.Optional(CONF_MAX_DISCOVERED_CHARACTERISTICS, default=50): cv.int_range(
            min=1, max=500
        ),
        cv.Optional(CONF_MAX_CONNECTIONS): cv.All(
            cv.positive_int, cv.Range(min=1, max=IDF_MAX_CONNECTIONS)
        ),
        cv.Optional(CONF_USE_PSRAM): cv.All(
            cv.only_on_esp32, cv.requires_component(PSRAM_DOMAIN), cv.boolean
        ),
    }
).extend(cv.COMPONENT_SCHEMA)


def _validate_key_sizes(config: ConfigType) -> ConfigType:
    if (
        CONF_MIN_KEY_SIZE in config
        and CONF_MAX_KEY_SIZE in config
        and config[CONF_MIN_KEY_SIZE] > config[CONF_MAX_KEY_SIZE]
    ):
        raise cv.Invalid(
            f"min_key_size ({config[CONF_MIN_KEY_SIZE]}) must be "
            f"less than or equal to "
            f"max_key_size ({config[CONF_MAX_KEY_SIZE]})"
        )
    return config


CONFIG_SCHEMA = cv.All(CONFIG_SCHEMA, _validate_key_sizes)


def validate_variant(_: ConfigType) -> None:
    variant = get_esp32_variant()
    if variant in NO_BLUETOOTH_VARIANTS:
        raise cv.Invalid(f"{variant} does not support Bluetooth")


def consume_connection_slots(
    value: int, consumer: str
) -> Callable[[MutableMapping], MutableMapping]:
    """Reserve BLE connection slots for a component.

    Args:
        value: Number of connection slots to reserve
        consumer: Name of the component consuming the slots

    Returns:
        A validator function that records the slot usage
    """

    def _consume_connection_slots(config: MutableMapping) -> MutableMapping:
        data: dict[str, Any] = CORE.data.setdefault(DOMAIN, {})
        slots: list[str] = data.setdefault(KEY_USED_CONNECTION_SLOTS, [])
        slots.extend([consumer] * value)
        return config

    return _consume_connection_slots


def validate_connection_slots(max_connections: int) -> None:
    """Validate that BLE connection slots don't exceed the configured maximum."""
    # Skip validation in testing mode to allow component grouping
    if CORE.testing_mode:
        return

    ble_data = CORE.data.get(DOMAIN, {})
    used_slots = ble_data.get(KEY_USED_CONNECTION_SLOTS, [])
    num_used = len(used_slots)

    if num_used <= max_connections:
        return

    slot_users = ", ".join(used_slots)

    if num_used > IDF_MAX_CONNECTIONS:
        raise cv.Invalid(
            f"BLE components require {num_used} connection slots but maximum is {IDF_MAX_CONNECTIONS}. "
            f"Reduce the number of BLE clients. Components: {slot_users}"
        )

    _LOGGER.warning(
        "BLE components require %d connection slot(s) but only %d configured. "
        "Please set 'max_connections: %d' in the 'esp32_ble' component. "
        "Components: %s",
        num_used,
        max_connections,
        num_used,
        slot_users,
    )


def validate_classic_bt_target(path: list[str] | None = None) -> None:
    """Validate the controller target for Classic users during final validation."""
    if get_esp32_variant() != const.VARIANT_ESP32:
        raise cv.Invalid(
            "Bluetooth Classic requires the original ESP32",
            path=path,
        )
    if ESP32_HOSTED_DOMAIN in fv.full_config.get(CORE.config):
        raise cv.Invalid(
            "Bluetooth Classic requires the local ESP32 controller", path=path
        )


def validate_name_with_mac_suffix(config: ConfigType) -> None:
    """With name_add_mac_suffix the ASCII "-AABBCC" is appended, leaving the name 7 fewer bytes."""
    if (name := config.get(CONF_NAME)) is None:
        return
    if not fv.full_config.get()[CONF_ESPHOME][CONF_NAME_ADD_MAC_SUFFIX]:
        return
    try:
        cv.ByteLength(max=NAME_MAX_BYTES - MAC_SUFFIX_BYTES)(name)
    except cv.Invalid as err:
        raise cv.Invalid(
            f"{err.msg} name_add_mac_suffix appends {MAC_SUFFIX_BYTES} more.",
            path=[CONF_NAME],
        ) from err


# Components that call Bluedroid's BLE 4.2 scan, advertising or connect API, which ESP-IDF
# compiles out when CONFIG_BT_BLE_42_FEATURES_SUPPORTED is off.
BLE_42_API_USERS = (
    "ble_client",
    "bluetooth_proxy",
    "esp32_ble_beacon",
    "esp32_ble_server",
    "esp32_ble_tracker",
)


def validate_ble_feature_sets(config: ConfigType) -> None:
    """Reject BLE feature sets that break the connections or the build.

    With 4.2 and 5.0 both on, Bluedroid switches every later connect to the BLE 5.0 command
    after the first PHY update, which the controller refuses until a reboot. With 4.2 off,
    the scan, advertising and connect calls ESPHome makes are not built and linking fails.
    """
    ble_42, ble_50 = ble_feature_sets(
        local_controller=ESP32_HOSTED_DOMAIN not in fv.full_config.get()
    )
    connection_users = CORE.data.get(DOMAIN, {}).get(KEY_USED_CONNECTION_SLOTS)
    if not ble_42:
        users = [name for name in BLE_42_API_USERS if name in CORE.loaded_integrations]
        if config[CONF_ADVERTISING]:
            users.append("esp32_ble advertising")
        if users:
            raise cv.Invalid(
                f"{', '.join(sorted(users))} {'needs' if len(users) == 1 else 'need'} BLE 4.2 "
                f"features: {'it uses' if len(users) == 1 else 'they use'} the BLE scan, "
                "advertising and connect functions that ESP-IDF leaves out when "
                "CONFIG_BT_BLE_42_FEATURES_SUPPORTED is off, so the firmware would not link. "
                "Remove CONFIG_BT_BLE_42_FEATURES_SUPPORTED: n from sdkconfig_options."
                + (
                    " Also remove CONFIG_BT_BLE_50_FEATURES_SUPPORTED, which breaks BLE "
                    "connections when 4.2 is on."
                    if ble_50 and connection_users
                    else ""
                )
            )
        return
    if not connection_users or not ble_50:
        return
    users = connection_users
    raise cv.Invalid(
        "CONFIG_BT_BLE_50_FEATURES_SUPPORTED cannot be enabled together with BLE 4.2 "
        f"features when BLE connections are made (by {', '.join(sorted(set(users)))}). With "
        "both enabled, ESP-IDF's Bluedroid stack sends every new connection as a BLE "
        "5.0 request after the first PHY update, the controller refuses it, and "
        "connections fail with status 133 until a reboot. Remove "
        "CONFIG_BT_BLE_50_FEATURES_SUPPORTED from sdkconfig_options; BLE 5.0 features "
        "are off by default."
    )


def final_validation(config: ConfigType) -> None:
    validate_variant(config)
    if config[CONF_CLASSIC_BT]:
        validate_classic_bt_target(path=[CONF_CLASSIC_BT])
    if not config[CONF_CLASSIC_BT] and CONF_CLASSIC_MAX_ACL_CONNECTIONS in config:
        raise cv.Invalid(
            "classic_max_acl_connections requires classic_bt: true",
            path=[CONF_CLASSIC_MAX_ACL_CONNECTIONS],
        )
    if psram.is_enabled():
        _get_queue().size = BLE_QUEUE_SIZE_PSRAM
    validate_name_with_mac_suffix(config)
    validate_ble_feature_sets(config)

    # ESP32-C2 has very limited RAM (~272KB). Without releasing BLE IRAM,
    # esp_bt_controller_init fails with ESP_ERR_NO_MEM.
    # CONFIG_BT_RELEASE_IRAM changes the memory layout so IRAM and DRAM share
    # space more flexibly, giving the BT controller enough contiguous memory.
    # This requires CONFIG_ESP_SYSTEM_PMP_IDRAM_SPLIT to be disabled.
    if get_esp32_variant() == VARIANT_ESP32C2:
        add_idf_sdkconfig_option("CONFIG_BT_RELEASE_IRAM", True)
        add_idf_sdkconfig_option("CONFIG_ESP_SYSTEM_PMP_IDRAM_SPLIT", False)

    # Set GATT Client/Server sdkconfig options based on which components are loaded
    full_config = fv.full_config.get()

    # Resolve the deprecated tracker option before validating or generating limits.
    max_connections = config.setdefault(
        CONF_MAX_CONNECTIONS,
        # Legacy tracker configurations accepted zero; keep the controller default
        # for that value since the original ESP32 requires at least one BLE link.
        full_config.get("esp32_ble_tracker", {}).get(CONF_MAX_CONNECTIONS)
        or DEFAULT_MAX_CONNECTIONS,
    )
    validate_connection_slots(max_connections)
    # Each connection slot is one registered GATT client
    _get_queue().reserve = queue_reserve(
        len(CORE.data.get(DOMAIN, {}).get(KEY_USED_CONNECTION_SLOTS, [])),
        "esp32_ble_server" in full_config,
        max_connections,
    )

    # Check if hosted bluetooth is being used
    if ESP32_HOSTED_DOMAIN in full_config:
        add_idf_sdkconfig_option("CONFIG_BT_CLASSIC_ENABLED", False)
        add_idf_sdkconfig_option("CONFIG_BT_BLE_ENABLED", True)
        add_idf_sdkconfig_option("CONFIG_BT_BLUEDROID_ENABLED", True)
        add_idf_sdkconfig_option("CONFIG_BT_CONTROLLER_DISABLED", True)
        add_idf_sdkconfig_option("CONFIG_ESP_HOSTED_HOST_FEAT_BT", True)

    # Check if BLE Client is needed (via esp32_ble_tracker or esp32_ble_client)
    has_ble_client = _has_gatt_client(full_config)

    # Check if BLE Server is needed
    has_ble_server = "esp32_ble_server" in full_config

    # ESP-IDF BLE stack requires GATT Server to be enabled when GATT Client is enabled
    # This is an internal dependency in the Bluedroid stack
    # See: https://github.com/espressif/esp-idf/issues/17724
    add_idf_sdkconfig_option("CONFIG_BT_GATTS_ENABLE", has_ble_server or has_ble_client)
    add_idf_sdkconfig_option("CONFIG_BT_GATTC_ENABLE", has_ble_client)
    # Bluedroid's Kconfig defaults, RISC-V BTC set outright; esp32_ble_tracker raises BTU
    if uses_riscv_picolibc():
        set_idf_sdkconfig_default(
            "CONFIG_BT_BTC_TASK_STACK_SIZE",
            RISCV_BTC_TASK_STACK_SIZE - picolibc_task_stack_trim(),
        )
    else:
        set_idf_task_stack_default("CONFIG_BT_BTC_TASK_STACK_SIZE", BTC_TASK_STACK_SIZE)
    set_idf_task_stack_default("CONFIG_BT_BTU_TASK_STACK_SIZE", 4352)

    classic_connections = (
        config.get(CONF_CLASSIC_MAX_ACL_CONNECTIONS, 1)
        if config[CONF_CLASSIC_BT]
        else 0
    )
    if classic_connections and not _needs_ble(config, full_config):
        max_connections = 0
    _configure_connection_limits(max_connections, classic_connections)

    # C3/S3 controller: 828 B of DMA-capable RAM per activity slot, IDF default 6. Size it for the
    # connections and one scan, plus two while advertising: the controller refuses the last link
    # (Memory Full) with only one. BLE 5.0 keeps the default, as extended advertising and periodic
    # sync take slots of their own.
    _, ble_50 = ble_feature_sets()
    if get_esp32_variant() in (VARIANT_ESP32C3, VARIANT_ESP32S3) and not ble_50:
        scanning = "esp32_ble_tracker" in full_config
        advertising = (
            config[CONF_ADVERTISING]
            or has_ble_server
            or "esp32_ble_beacon" in full_config
        )
        set_idf_sdkconfig_default(
            "CONFIG_BT_CTRL_BLE_MAX_ACT",
            min(max_connections + scanning + 2 * advertising, CTRL_BLE_MAX_ACT_LIMIT),
        )
    # These controllers refuse links past CONFIG_BT_LE_MAX_CONNECTIONS (IDF default 3) with Conn Limit Exceeded
    if get_esp32_variant() in LE_MAX_CONNECTIONS_VARIANTS:
        add_idf_sdkconfig_option("CONFIG_BT_LE_MAX_CONNECTIONS", max_connections)


def _needs_ble(config: ConfigType, full_config: ConfigType) -> bool:
    return (
        config[CONF_ADVERTISING]
        or any(domain in full_config for domain in BLE_42_API_USERS)
        or _has_gatt_client(full_config)
        or bool(CORE.data.get(DOMAIN, {}).get(KEY_USED_CONNECTION_SLOTS))
    )


def _configure_connection_limits(
    max_connections: int, classic_connections: int
) -> None:
    # ESPHome reserves one additional slot for BLE advertising/scanning.
    host_capacity = classic_connections + (
        max_connections + 1 if max_connections else 0
    )
    if classic_connections and host_capacity > IDF_MAX_CONNECTIONS:
        raise cv.Invalid(
            f"{max_connections} BLE connections + {classic_connections} Classic connections "
            f"+ 1 advertising/scanning slot require {host_capacity} Bluedroid slots; "
            f"maximum is {IDF_MAX_CONNECTIONS} on ESP32. Reduce max_connections "
            "or classic_max_acl_connections.",
            path=[CONF_MAX_CONNECTIONS],
        )
    add_idf_sdkconfig_option("CONFIG_BT_ACL_CONNECTIONS", host_capacity)

    # Set controller-specific max connections for ESP32 (classic)
    # CONFIG_BTDM_CTRL_BLE_MAX_CONN is ESP32-specific controller limit (just connections, not ADV/SCAN)
    # For newer chips (C3/S3/etc), different configs are used automatically
    if max_connections:
        add_idf_sdkconfig_option("CONFIG_BTDM_CTRL_BLE_MAX_CONN", max_connections)


FINAL_VALIDATE_SCHEMA = final_validation


def request_classic_bt() -> None:
    """Enable BR/EDR, retaining BLE when configured."""
    try:
        validate_classic_bt_target()
    except cv.Invalid as err:
        raise EsphomeError(f"esp32_ble: {err.msg}") from err
    cg.add_define("USE_ESP32_BLE_CLASSIC_BT")


@coroutine_with_priority(CoroPriority.FINAL)
async def _finalize_bluetooth_mode() -> None:
    # Components can request Classic or register BLE handlers in any codegen order.
    if Define("USE_ESP32_BLE_CLASSIC_BT") in CORE.defines:
        config = CORE.config[DOMAIN]
        needs_ble = (
            _needs_ble(config, CORE.config)
            or Define("USE_ESP32_BLE_ADVERTISING") in CORE.defines
            or any(
                cg.get_slot_count(f"ESPHOME_ESP32_BLE_{kind}_EVENT_HANDLER_COUNT")
                for kind in ("GAP", "GAP_SCAN", "GATTC", "GATTS")
            )
        )
        _configure_classic_bt(config, needs_ble)
        if not needs_ble:
            return

    queue = _get_queue()
    queue_size = queue.size + queue.reserve - BLE_QUEUE_MIN_RESERVE
    cg.add_define("ESPHOME_ESP32_BLE_QUEUE_SIZE", queue_size)
    cg.add_define("ESPHOME_ESP32_BLE_QUEUE_RESERVE", queue.reserve)
    # Pool the events in the original ESP32's 32-bit-only IRAM heap when it holds them. On boards with PSRAM they
    # go to PSRAM instead (ble.h)
    cg.word_only_feature(
        WORD_ONLY_EVENTS, BLE_EVENT_SIZE, count=queue_size - 1, psram=True
    )
    # The queue and pool slot arrays (BLE_QUEUE_HEAP_SLOTS) are always allocated there
    cg.word_only_reserve(queue_size * 4, count=2)

    # ESP-IDF 5.5.6 and 6.1.1 drop BLE bond keys on re-encryption. These symbols
    # only exist when Bluedroid includes BLE.
    if idf_private_headers_supported() and _drops_bond_keys(idf_version()):
        cg.add_define("USE_ESP32_BLE_BLUEDROID_BOND_KEYS")
        _wrap_bluedroid_symbols("smp_check_auth_req", "btm_sec_clear_ble_keys")
        add_src_cmake(bluedroid_headers_cmake("bluedroid_bond_keys.c"))


def _configure_classic_bt(config: ConfigType, needs_ble: bool) -> None:
    classic_connections = config.get(CONF_CLASSIC_MAX_ACL_CONNECTIONS, 1)
    try:
        _configure_connection_limits(
            config.get(CONF_MAX_CONNECTIONS, DEFAULT_MAX_CONNECTIONS)
            if needs_ble
            else 0,
            classic_connections,
        )
    except cv.Invalid as err:
        raise EsphomeError(f"esp32_ble: {err.msg}") from err
    add_idf_sdkconfig_option(
        "CONFIG_BTDM_CTRL_MODE_BTDM"
        if needs_ble
        else "CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY",
        True,
    )
    add_idf_sdkconfig_option("CONFIG_BT_BLE_ENABLED", needs_ble)
    add_idf_sdkconfig_option("CONFIG_BT_CLASSIC_ENABLED", True)
    add_idf_sdkconfig_option(
        "CONFIG_BTDM_CTRL_BR_EDR_MAX_ACL_CONN", classic_connections
    )
    add_idf_sdkconfig_option("CONFIG_BTDM_CTRL_BR_EDR_MAX_SYNC_CONN", 0)


# Event queue length (MAX_BLE_QUEUE_SIZE in ble.h): 64 plus the ring buffer esp32_ble_tracker used to have, which
# was larger with PSRAM
BLE_QUEUE_SIZE = 88
BLE_QUEUE_SIZE_PSRAM = 100
# Slots above the advertisement and notification limit, kept for scan and link state changes (ble.cpp). Bluedroid
# sends each link's disconnect to every GATT client and to the GATT server, so a link going down costs one event per
# registration plus the CLOSE, and all links can drop at once; 4 more cover a scan stop and restart. Up to 3 clients
# alone fit in the minimum, and more grow the queue instead of shrinking the advertisement share.
BLE_QUEUE_MIN_RESERVE = 16


def queue_reserve(clients: int, server: bool, max_connections: int) -> int:
    """Events kept free for state changes with `clients` GATT clients (one link each); a GATT server can take
    incoming links up to `max_connections`."""
    clients = min(clients, IDF_MAX_CONNECTIONS)
    links = (
        min(max(clients, max_connections), IDF_MAX_CONNECTIONS) if server else clients
    )
    return max(BLE_QUEUE_MIN_RESERVE, 4 + links * (clients + server + 1))


# Size of one BLEEvent; ble.cpp checks it on the word-only build
BLE_EVENT_SIZE = 84
WORD_ONLY_EVENTS = "USE_ESP32_BLE_WORD_ONLY_EVENTS"


@dataclass
class _QueueData:
    size: int = BLE_QUEUE_SIZE
    reserve: int = BLE_QUEUE_MIN_RESERVE


_get_queue = core_data_accessor(f"{DOMAIN}_queue", _QueueData)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    cg.add(var.set_enable_on_boot(config[CONF_ENABLE_ON_BOOT]))
    cg.add(var.set_io_capability(config[CONF_IO_CAPABILITY]))

    if (
        CONF_AUTH_REQ_MODE in config
        or CONF_MAX_KEY_SIZE in config
        or CONF_MIN_KEY_SIZE in config
    ):
        cg.add_define("ESPHOME_ESP32_BLE_EXTENDED_AUTH_PARAMS", None)

    cg.add_optional(var.set_auth_req, config.get(CONF_AUTH_REQ_MODE))
    cg.add_optional(var.set_max_key_size, config.get(CONF_MAX_KEY_SIZE))
    cg.add_optional(var.set_min_key_size, config.get(CONF_MIN_KEY_SIZE))

    cg.add(var.set_advertising_cycle_time(config[CONF_ADVERTISING_CYCLE_TIME]))
    cg.add_optional(var.set_name, config.get(CONF_NAME))
    await cg.register_component(var, config)

    # Define max connections for use in C++ code (e.g., ble_server.h)
    max_connections = config.get(CONF_MAX_CONNECTIONS, DEFAULT_MAX_CONNECTIONS)
    cg.add_define("USE_ESP32_BLE_MAX_CONNECTIONS", max_connections)

    request_bluetooth()
    CORE.add_job(_set_scan_duplicate_cache_size)

    if config[CONF_CLASSIC_BT]:
        request_classic_bt()

    # Replace Bluedroid's only two sscanf callers so the C library's scanf engine is
    # not linked; see bluedroid_hex_wraps.cpp. The ROM only provides sscanf for newlib,
    # which IDF 6.0 replaced with picolibc.
    if not CORE.using_arduino and (
        idf_version() >= cv.Version(6, 0, 0)
        or get_esp32_variant() not in ROM_SSCANF_VARIANTS
    ):
        cg.add_define("USE_ESP32_BLE_BLUEDROID_HEX_WRAPS")
        _wrap_bluedroid_symbols("btc_config_get_bin", "string_to_bdaddr")
        # The headers only feed bluedroid_hex_wraps.cpp's ESP-IDF drift checks
        add_src_cmake(bluedroid_headers_cmake("bluedroid_hex_wraps.cpp"))

    CORE.add_job(_finalize_bluetooth_mode)

    # Bluedroid runs a queued MTU or execute write request that fails at once again until the BTU task stack
    # overflows (see bluedroid_gattc_queue.c); every ESP-IDF release so far. Private headers, as above.
    if idf_private_headers_supported() and _has_gatt_client(CORE.config):
        cg.add_define("USE_ESP32_BLE_BLUEDROID_GATTC_QUEUE")
        _wrap_bluedroid_symbols(
            "bta_gattc_cfg_mtu",
            "bta_gattc_execute",
            "GATTC_ConfigureMTU",
            "GATTC_ExecuteWrite",
        )
        add_src_cmake(bluedroid_headers_cmake("bluedroid_gattc_queue.c"))

    # ESP-IDF 5.5.6, 6.0.3 and 6.1.1 end GATT discovery on a response listing handles out of order
    # (see bluedroid_gattc_order.cpp). It needs no Bluedroid headers, so any toolchain works.
    if _has_gatt_client(CORE.config) and _has_strict_handle_order(idf_version()):
        cg.add_define("USE_ESP32_BLE_GATTC_HANDLE_ORDER")
        _wrap_bluedroid_symbols("gatt_client_handle_server_rsp")

    # esp_bluedroid_disable() with a link up takes 5 s and leaks about 1 KB (see bluedroid_dm_disable.c);
    # every ESP-IDF release so far. Private headers, as above.
    if idf_private_headers_supported():
        cg.add_define("USE_ESP32_BLE_BLUEDROID_DM_DISABLE")
        _wrap_bluedroid_symbols("bta_sys_hw_register", "bta_dm_sm_disable")
        add_src_cmake(bluedroid_headers_cmake("bluedroid_dm_disable.c"))

    # Bluedroid ends the link whose handle a failed LE connection reports, which can be a live link or a waiting open
    # (see bluedroid_conn_fail_handle.cpp); every ESP-IDF release so far. It needs no Bluedroid headers.
    if _has_gatt_client(CORE.config):
        cg.add_define("USE_ESP32_BLE_BLUEDROID_CONN_FAIL_HANDLE")
        _wrap_bluedroid_symbols("btm_ble_conn_complete")

    # When PSRAM and BT are used together, Bluedroid should prefer SPIRAM for
    # heap allocations and use dynamic (heap-based) environment memory tables
    # instead of large static DRAM arrays. This frees ~40 kB of internal RAM.
    # Reference: Espressif ADF Design Considerations
    # https://espressif-docs.readthedocs-hosted.com/projects/esp-adf/en/latest/
    #            design-guide/design-considerations.html
    if config.get(CONF_USE_PSRAM, False):
        cg.add_define("USE_ESP32_BLE_PSRAM")
        # CONFIG_BT_ALLOCATION_FROM_SPIRAM_FIRST is only available on ESP32
        # (BTDM dual-mode controller). BLE-only SoCs (C3, S3, C2, H2) do not
        # expose this Kconfig symbol; applying it there would cause a build error.
        if get_esp32_variant() == const.VARIANT_ESP32:
            add_idf_sdkconfig_option("CONFIG_BT_ALLOCATION_FROM_SPIRAM_FIRST", True)
        # CONFIG_BT_BLE_DYNAMIC_ENV_MEMORY applies to all Bluedroid-enabled variants.
        add_idf_sdkconfig_option("CONFIG_BT_BLE_DYNAMIC_ENV_MEMORY", True)

    # Register the core BLE loggers that are always needed
    register_bt_logger(BTLoggers.GAP, BTLoggers.BTM, BTLoggers.HCI)

    # Apply logger settings if log disabling is enabled
    if config.get(CONF_DISABLE_BT_LOGS, False):
        # Disable all Bluetooth loggers that are not required
        required_loggers = _get_required_loggers()
        for logger in BTLoggers:
            if logger not in required_loggers:
                add_idf_sdkconfig_option(f"{logger.value}_NONE", True)
        # Bluedroid warns on every failed connection parameter update, and a peer can ask for parameters it then
        # rejects every second for minutes; keep only L2CAP errors (the other L2CAP warnings go quiet too)
        if BTLoggers.L2CAP in required_loggers:
            add_idf_sdkconfig_option(f"{BTLoggers.L2CAP.value}_ERROR", True)

    # Set BLE connection establishment timeout to match aioesphomeapi/bleak-retry-connector
    # Default is 20 seconds instead of ESP-IDF's 30 seconds. Because there is no way to
    # cancel a BLE connection in progress, when aioesphomeapi times out at 20 seconds,
    # the connection slot remains occupied for the remaining time, preventing new connection
    # attempts and wasting valuable connection slots.
    if CONF_CONNECTION_TIMEOUT in config:
        timeout_seconds = int(config[CONF_CONNECTION_TIMEOUT].total_seconds)
        add_idf_sdkconfig_option("CONFIG_BT_BLE_ESTAB_LINK_CONN_TOUT", timeout_seconds)
        # Increase GATT client connection retry count for problematic devices
        # Default in ESP-IDF is 3, we increase to 10 for better reliability with
        # low-power/timing-sensitive devices
        add_idf_sdkconfig_option("CONFIG_BT_GATTC_CONNECT_RETRY_COUNT", 10)

    # Set the maximum number of notification registrations
    # This controls how many BLE characteristics can have notifications enabled
    # across all connections for a single GATT client interface
    # https://github.com/esphome/issues/issues/6808
    if CONF_MAX_NOTIFICATIONS in config:
        add_idf_sdkconfig_option(
            "CONFIG_BT_GATTC_NOTIF_REG_MAX", config[CONF_MAX_NOTIFICATIONS]
        )

    # Bluedroid drops characteristics past this many services plus characteristics
    # of one service (IDF default 40); the list is only allocated during discovery.
    add_idf_sdkconfig_option(
        "CONFIG_BT_GATTC_MAX_CACHE_CHAR", config[CONF_MAX_DISCOVERED_CHARACTERISTICS]
    )

    cg.add_define("USE_ESP32_BLE")

    if config[CONF_ADVERTISING]:
        cg.add_define("USE_ESP32_BLE_ADVERTISING")
        cg.add_define("USE_ESP32_BLE_UUID")


BLE_AUTOMATION_SCHEMA = cv.Schema({cv.GenerateID(): cv.use_id(ESP32BLE)})

automation.register_apply_condition("ble.enabled", BLE_AUTOMATION_SCHEMA, "is_active()")

for _name, _call in (("ble.enable", "enable()"), ("ble.disable", "disable()")):
    automation.register_apply_action(
        _name, BLE_AUTOMATION_SCHEMA, automation.ApplyCall(_call)
    )


def _has_gatt_client(config: ConfigType) -> bool:
    """Whether Bluedroid's GATT client is built: the tracker (and bluetooth_proxy) or esp32_ble_client."""
    return "esp32_ble_tracker" in config or "esp32_ble_client" in config


def _drops_bond_keys(version: cv.Version) -> bool:
    """Whether this ESP-IDF clears a bonded device's keys when it re-encrypts."""
    return cv.Version(5, 5, 6) <= version < cv.Version(
        6, 0, 0
    ) or version >= cv.Version(6, 1, 1)


def _has_strict_handle_order(version: cv.Version) -> bool:
    """Whether this ESP-IDF rejects discovery responses whose handles are out of order.

    ESP-IDF 6.1.0 was released before the check reached the 6.1 line.
    """
    return (
        cv.Version(5, 5, 6) <= version < cv.Version(6, 0, 0)
        or cv.Version(6, 0, 3) <= version < cv.Version(6, 1, 0)
        or version >= cv.Version(6, 1, 1)
    )


# ble_advertising.cpp is fully #ifdef'd on USE_ESP32_BLE_ADVERTISING, set
# when advertising is enabled here or by esp32_ble_server / esp32_ble_beacon.
FILTER_SOURCE_FILES = filter_source_files_from_defines(
    {
        "ble_advertising.cpp": "USE_ESP32_BLE_ADVERTISING",
        "bluedroid_hex_wraps.cpp": "USE_ESP32_BLE_BLUEDROID_HEX_WRAPS",
        "bluedroid_bond_keys.c": "USE_ESP32_BLE_BLUEDROID_BOND_KEYS",
        "bluedroid_gattc_queue.c": "USE_ESP32_BLE_BLUEDROID_GATTC_QUEUE",
        "bluedroid_gattc_order.cpp": "USE_ESP32_BLE_GATTC_HANDLE_ORDER",
        "bluedroid_dm_disable.c": "USE_ESP32_BLE_BLUEDROID_DM_DISABLE",
        "bluedroid_conn_fail_handle.cpp": "USE_ESP32_BLE_BLUEDROID_CONN_FAIL_HANDLE",
    }
)

from collections.abc import Callable
from dataclasses import astuple, dataclass, field, fields
import logging
from typing import Any

from esphome import automation
import esphome.codegen as cg
from esphome.components import esp32
from esphome.components.canbus import CONF_CANBUS_ID, CanbusComponent
from esphome.components.const import CONF_HARDWARE_VERSION, CONF_SERIAL_NUMBER
import esphome.config_validation as cv
from esphome.const import (
    CONF_COMMAND,
    CONF_ID,
    CONF_IDENTITY,
    CONF_INDEX,
    CONF_ON_ERROR,
    CONF_ON_SUCCESS,
    CONF_ON_VALUE,
    CONF_SIZE,
    CONF_TIMEOUT,
    CONF_VALUE,
)
from esphome.core import CORE, ID, EsphomeError
from esphome.coroutine import CoroPriority, coroutine_with_priority
from esphome.cpp_generator import MockObj, TemplateArgsType
import esphome.final_validate as fv
from esphome.helpers import fnv1a_32bit_hash
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@mrk-its"]
DEPENDENCIES = ["canbus"]
DOMAIN = "canopen"
MULTI_CONF = True

CONF_CANOPEN_ID = "canopen_id"
CONF_NODE_ID = "node_id"
CONF_HEARTBEAT_INTERVAL = "heartbeat_interval"
CONF_HEARTBEAT_CLIENTS = "heartbeat_clients"
CONF_ON_NODE_EVENT = "on_node_event"
CONF_ON_HEARTBEAT = "on_heartbeat"
CONF_ON_EMCY = "on_emcy"
CONF_ON_NMT_STATE_CHANGE = "on_nmt_state_change"
CONF_NMT_STARTUP = "nmt_startup"
CONF_SDO_BLOCK_SIZE = "sdo_block_size"
CONF_RESPONSE_TIMEOUT = "response_timeout"
CONF_SDO_CLIENT = "sdo_client"
CONF_NMT_MASTER = "nmt_master"
CONF_SUBINDEX = "subindex"
CONF_VENDOR_ID = "vendor_id"
CONF_PRODUCT_CODE = "product_code"
CONF_REVISION_NUMBER = "revision_number"
CONF_DEVICE_NAME = "device_name"
CONF_SOFTWARE_VERSION = "software_version"

# https://github.com/esphome-libs/CANopenNode: upstream plus ESPHome's CO_driver_target.h
CANOPENNODE_VERSION = "4.1.0-esphome.2"

ns = cg.esphome_ns.namespace("canopen")
CANopenComponent = ns.class_("CANopenComponent", cg.Component)
CANopenNode = ns.class_("CANopenNode")
PdoParams = ns.struct("PdoParams")
OdTable = ns.struct("OdTable")
NMTState = ns.enum("NMTState", is_class=True)
NodeEvent = ns.enum("NodeEvent", is_class=True)
Emergency = ns.struct("Emergency")
SDOResult = ns.enum("SDOResult", is_class=True)
NMTCommand = ns.enum("NMTCommand", is_class=True)

# a hub without node_id (CANopenComponent::NO_NODE_ID): SDO client only, no CANopen node
NO_NODE_ID = 0

NMT_COMMANDS = {
    "start": NMTCommand.NMT_COMMAND_START,
    "stop": NMTCommand.NMT_COMMAND_STOP,
    "pre_operational": NMTCommand.NMT_COMMAND_PRE_OPERATIONAL,
    "reset_node": NMTCommand.NMT_COMMAND_RESET_NODE,
    "reset_communication": NMTCommand.NMT_COMMAND_RESET_COMMUNICATION,
}


@dataclass
class PdoCounts:
    rpdos: int = 0
    tpdos: int = 0

    @property
    def total(self) -> int:
        return self.rpdos + self.tpdos


@dataclass
class OdCounts:
    """Room in a hub's OdTable, in OdTable's template order; strings count as vars."""

    vars: int = 0
    arrays: int = 0
    records: int = 0
    record_subs: int = 0
    handlers: int = 0

    def add(self, other: "OdCounts") -> None:
        for f in fields(self):
            setattr(self, f.name, getattr(self, f.name) + getattr(other, f.name))


@dataclass
class CANopenData:
    # the enable_*() parts already compiled in
    enabled: set[str] = field(default_factory=set)
    # canbus id -> the canopen nodes on it, in config order (to_code links them, see set_next_local())
    local_nodes: dict[str, list[MockObj]] = field(default_factory=dict)
    # hubs with a register_node() heartbeat_timeout
    monitoring_hubs: set[str] = field(default_factory=set)
    # hub id -> request_pdos() / request_od() totals
    pdos: dict[str, PdoCounts] = field(default_factory=dict)
    od: dict[str, OdCounts] = field(default_factory=dict)
    # hub id -> placeholder after the hub's constructor, filled in _final_build_flags() once all sizes are known
    table_setup: dict[str, cg.RawStatement] = field(default_factory=dict)


def _get_data() -> CANopenData:
    if DOMAIN not in CORE.data:
        CORE.data[DOMAIN] = CANopenData()
    return CORE.data[DOMAIN]


def _enable_once(key: str) -> bool:
    enabled = _get_data().enabled
    if key in enabled:
        return False
    enabled.add(key)
    return True


def _hub_configs() -> list[ConfigType]:
    """The validated canopen hub configs, for codegen checks (not a list in the C++ unit test build)."""
    hubs = CORE.config.get(DOMAIN)
    return hubs if isinstance(hubs, list) else []


def enable_sdo_client() -> None:
    """Compile the SDO client (read_sdo(), write_sdo(), ...): for actions and components that use it."""
    if not _enable_once("sdo_client"):
        return
    hubs = _hub_configs()
    for hub in hubs:
        if hub.get(CONF_SDO_CLIENT) is False:
            raise EsphomeError(
                f"canopen {hub[CONF_ID]} has sdo_client: false, but the SDO client is used (canopen.sdo_read / "
                "canopen.sdo_write actions or a component); remove sdo_client: false"
            )
    cg.add_define("USE_CANOPEN_SDO_CLIENT")
    # enable | segmented, with the fifo, and local (requests to our own node id use our OD) only when a hub has a
    # node id; the unit test build has no hubs and tests nodes. No block transfer: it's optional in CiA 301, a server
    # without it aborts the request, and the client doesn't fall back to segmented.
    local = not hubs or any(CONF_NODE_ID in hub for hub in hubs)
    cg.add_build_flag(f"-DCO_CONFIG_SDO_CLI={'0x0B' if local else '0x03'}")
    cg.add_build_flag("-DCO_CONFIG_FIFO=0x01")
    # one segment: drained before the next one is requested (sdo_client.cpp)
    cg.add_build_flag("-DCO_CONFIG_SDO_CLI_BUFFER_SIZE=7")


# CANopenNode's minimum server buffer for block transfer (CO_SDOserver.c checks it)
SDO_BLOCK_BUFFER_SIZE = 900


def enable_sdo_block(block_size: int) -> None:
    """SDO server block transfer (CiA 301), e.g. for firmware or log uploads.

    `block_size` (1..127) caps the segments per block the server announces for downloads (the client sends a
    block back to back, so it must fit the CAN receive path); for uploads the client chooses it. Without block
    transfer the server is segmented only, with a 32-byte buffer.

    These are CANopenNode build flags, so they apply to every canopen node of the firmware: a node's
    sdo_block_size (validated to be the same on all of them) wins over `block_size`, otherwise the first call
    sets it.
    """
    if not _enable_once("sdo_block"):
        return
    configured = {
        hub[CONF_SDO_BLOCK_SIZE] for hub in _hub_configs() if CONF_SDO_BLOCK_SIZE in hub
    }
    if configured:
        block_size = configured.pop()
    # a bool passes cv.int_range (YAML `true` == 1) unchanged; the flags need the number
    block_size = int(block_size)
    # the YAML option is validated; a component's value isn't
    if not 1 <= block_size <= 127:
        raise EsphomeError(
            f"canopen: SDO block size {block_size} out of range, it must be 1 to 127"
        )
    cg.add_define("CANOPEN_SDO_BLOCK_SIZE", block_size)
    # segmented | block, the buffer for a whole block, the download block size cap (CO_CONFIG_SDO_SRV_BLKSIZE needs
    # the SDO server block size patch of the pinned CANopenNode), crc16 for the block CRC: ours (external, canopen.cpp),
    # without CANopenNode's 512-byte table
    cg.add_build_flag("-DCO_CONFIG_SDO_SRV=0x06")
    cg.add_build_flag(f"-DCO_CONFIG_SDO_SRV_BUFFER_SIZE={SDO_BLOCK_BUFFER_SIZE}")
    cg.add_build_flag(f"-DCO_CONFIG_SDO_SRV_BLKSIZE={block_size}")
    cg.add_build_flag("-DCO_CONFIG_CRC16=0x03")


def _enable_pdo(storage: bool) -> None:
    """Compile the PDO code and, with storage, the parameter storage (also used by the C++ unit tests)."""
    if _enable_once("pdo"):
        cg.add_define("USE_CANOPEN_PDO")
        # COB-IDs as configured: no predefined IDs for PDO 0-3, which would add the node id to a COB-ID equal to the
        # bare base (0x200 / 0x280 / ...)
        cg.add_build_flag("-DCO_RPDO_DEFAULT_CANID_COUNT=0")
        cg.add_build_flag("-DCO_TPDO_DEFAULT_CANID_COUNT=0")
    if storage and _enable_once("pdo_storage"):
        cg.add_define("USE_CANOPEN_PDO_STORAGE")
        # CO_storage, with our callbacks on the preferences
        cg.add_build_flag("-DCO_CONFIG_STORAGE=0x01")


def _pdo_build_flag(rpdos: bool, tpdos: bool) -> str:
    """CO_CONFIG_PDO: OD IO access (RPDO data reaches the handlers) | OD dynamic (records changed over SDO), plus
    each direction (enable | timers) only when a hub uses it; no SYNC."""
    flags = 0x4020 | (0x05 if rpdos else 0) | (0x0A if tpdos else 0)
    return f"-DCO_CONFIG_PDO=0x{flags:04X}"


def request_pdos(
    hub_id: ID, *, rpdos: int = 0, tpdos: int = 0, storage: bool = False
) -> None:
    """Reserve PDOs 0..rpdos - 1 / 0..tpdos - 1 on hub_id, from to_code; the largest request per hub wins.

    storage=True adds the 0x1010 / 0x1011 store / restore (for every hub). Callers check their hub with
    require_node_id().
    """
    _enable_pdo(storage)
    counts = _get_data().pdos.setdefault(str(hub_id), PdoCounts())
    counts.rpdos = max(counts.rpdos, rpdos)
    counts.tpdos = max(counts.tpdos, tpdos)


def request_od(
    hub_id: ID,
    *,
    vars: int = 0,
    arrays: int = 0,
    records: int = 0,
    record_subs: int = 0,
    handlers: int = 0,
) -> None:
    """Declare upper limits for the OD entries a component adds to hub_id, from to_code; summed per hub.

    vars: add_var() / add_string(), arrays: add_array(), records: add_record() calls, record_subs: all their subs
    (sub 0 included), handlers: set_object(). A set_hardware_version() call from C++ is vars=1.
    """
    counts = OdCounts(vars, arrays, records, record_subs, handlers)
    _get_data().od.setdefault(str(hub_id), OdCounts()).add(counts)


# The entries the hub adds itself, in its add_*_od_() functions
_NODE_OD_VARS = 6  # 0x1000/01/08/0A/14/17
_HARDWARE_VERSION_OD_VARS = 1  # 0x1009
_DEVICE_INFO_OD_RECORDS = 2  # 0x1018, 0x1200
_DEVICE_INFO_OD_RECORD_SUBS = 5 + 3
_SDO_CLIENT_OD_RECORDS = 1  # 0x1280
_SDO_CLIENT_OD_RECORD_SUBS = 4
_NODE_MONITOR_OD_ARRAYS = 1  # 0x1016
# per PDO a communication record and a mapping array
_RPDO_OD_RECORD_SUBS = 4  # subs 0, 1, 2, 5
_TPDO_OD_RECORD_SUBS = 5  # also 3
_PDO_STORAGE_OD_ARRAYS = 2  # 0x1010, 0x1011


def _own_od(hub: ConfigType) -> OdCounts:
    """The entries the hub adds itself in setup() for the features it has."""
    data = _get_data()
    od = OdCounts()
    if "sdo_client" in data.enabled:
        od.add(
            OdCounts(
                records=_SDO_CLIENT_OD_RECORDS, record_subs=_SDO_CLIENT_OD_RECORD_SUBS
            )
        )
    if CONF_NODE_ID not in hub:
        return od
    od.add(
        OdCounts(
            vars=_NODE_OD_VARS,
            records=_DEVICE_INFO_OD_RECORDS,
            record_subs=_DEVICE_INFO_OD_RECORD_SUBS,
        )
    )
    if CONF_HARDWARE_VERSION in hub:
        od.add(OdCounts(vars=_HARDWARE_VERSION_OD_VARS))
    if "node_monitor" in data.enabled and (
        hub[CONF_HEARTBEAT_CLIENTS] or str(hub[CONF_ID]) in data.monitoring_hubs
    ):
        od.add(OdCounts(arrays=_NODE_MONITOR_OD_ARRAYS))
    pdos = data.pdos.get(str(hub[CONF_ID]), PdoCounts())
    od.add(
        OdCounts(
            arrays=pdos.total,
            records=pdos.total,
            record_subs=pdos.rpdos * _RPDO_OD_RECORD_SUBS
            + pdos.tpdos * _TPDO_OD_RECORD_SUBS,
        )
    )
    if "pdo_storage" in data.enabled and pdos.total > 0:
        od.add(OdCounts(arrays=_PDO_STORAGE_OD_ARRAYS))
    return od


# monitor_node() calls; ESPHOME_CANOPEN_HEARTBEAT_CLIENTS sizes each hub's 0x1016 storage
_register_hb_client = cg.slot_list(
    "ESPHOME_CANOPEN_HEARTBEAT_CLIENTS", "monitor_node", DOMAIN
)


def enable_node_monitor() -> None:
    """Compile the heartbeat consumer; each node registers through _register_hb_client."""
    if not _enable_once("node_monitor"):
        return
    cg.add_define("USE_CANOPEN_NODE_MONITOR")


def _monitor_node(hub: MockObj, node_id: int, timeout: cv.TimePeriod) -> None:
    enable_node_monitor()
    cg.add(_register_hb_client(hub, node_id, timeout.total_milliseconds))


@coroutine_with_priority(CoroPriority.FINAL)
async def _final_build_flags() -> None:
    # after all codegen, register_node() included: CANopenNode's port header enables the consumer otherwise
    if "node_monitor" not in _get_data().enabled:
        cg.add_build_flag("-DCO_CONFIG_HB_CONS=0")
    # each hub has its own consumer, so another hub's heartbeat_clients don't help
    monitoring_hubs = _get_data().monitoring_hubs
    for hub in _hub_configs():
        if (
            CONF_ON_NODE_EVENT in hub
            and not hub.get(CONF_HEARTBEAT_CLIENTS)
            and str(hub[CONF_ID]) not in monitoring_hubs
        ):
            _LOGGER.warning(
                "canopen %s: on_node_event never fires, this hub monitors no node (heartbeat_clients, or "
                "register_node() with a heartbeat_timeout)",
                hub[CONF_ID],
            )
    # each hub's PDO table (RPDOs first, set_pdo_table() disables them), storage key and OD table, into the
    # placeholder
    data = _get_data()
    for hub in _hub_configs():
        key = str(hub[CONF_ID])
        var = await cg.get_variable(hub[CONF_ID])
        setters = []
        if (pdos := data.pdos.get(key, PdoCounts())).total > 0:
            table = cg.static_buffer(hub[CONF_ID], PdoParams, pdos.total)
            setters.append(var.set_pdo_table(table, pdos.rpdos, pdos.tpdos))
            # hubs on other buses may share a node id and PDO defaults: each keeps its own stored parameters
            if "pdo_storage" in data.enabled:
                setters.append(var.set_pdo_storage_key(fnv1a_32bit_hash(key)))
        od = _own_od(hub)
        od.add(data.od.get(key, OdCounts()))
        od_type = OdTable.template(*astuple(od))
        setters.append(
            var.get_od().set_table(cg.static_buffer(hub[CONF_ID], od_type, 1))
        )
        data.table_setup[key].text = "\n".join(
            str(cg.statement(setter)) for setter in setters
        )
    # the code linking handlers to their entries, only when a component declares one
    if any(od.handlers for od in data.od.values()):
        cg.add_define("USE_CANOPEN_OD_HANDLERS")
    if "pdo" in data.enabled:
        counts = data.pdos.values()
        cg.add_build_flag(
            _pdo_build_flag(any(c.rpdos for c in counts), any(c.tpdos for c in counts))
        )


def enable_nmt_master() -> None:
    """Compile the NMT master (send_nmt()): for actions and components that use it."""
    if not _enable_once("nmt_master"):
        return
    cg.add_define("USE_CANOPEN_NMT_MASTER")
    # callback change | master
    cg.add_build_flag("-DCO_CONFIG_NMT=0x03")


NODE_ID = cv.All(cv.int_, cv.Range(min=1, max=127))

# config of a CANopenNode subclass, see register_node()
CANOPEN_NODE_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_CANOPEN_ID): cv.use_id(CANopenComponent),
        cv.Required(CONF_NODE_ID): NODE_ID,
    }
)


def require_node_id(hub_id: ID, what: str) -> ConfigType:
    """Final validation: hub_id must have a node_id. Returns the hub's config."""
    hub = fv.get_declaring_config(hub_id)
    if CONF_NODE_ID not in hub:
        raise cv.Invalid(
            f"{what} needs a CANopen node: canopen {hub_id} has no node_id (SDO client only)"
        )
    return hub


def final_validate_canopen_node(config: ConfigType) -> ConfigType:
    """FINAL_VALIDATE_SCHEMA for CANOPEN_NODE_SCHEMA."""
    hub = require_node_id(config[CONF_CANOPEN_ID], "a canopen profile component")
    if hub[CONF_NODE_ID] == config[CONF_NODE_ID]:
        raise cv.Invalid(
            f"node_id 0x{config[CONF_NODE_ID]:02X} is the own id of canopen {config[CONF_CANOPEN_ID]}",
            path=[CONF_NODE_ID],
        )
    return config


async def register_node(
    var: MockObj,
    config: ConfigType,
    sdo: bool = False,
    nmt: bool = False,
    heartbeat_timeout: cv.TimePeriod | None = None,
) -> None:
    """Codegen for a CANopenNode subclass (CANOPEN_NODE_SCHEMA).

    A heartbeat_timeout (1 to 65535 ms, UINT16_MS) monitors the node; with heartbeat_clients the shortest wins.
    """
    if (
        heartbeat_timeout is not None
        and not 1 <= heartbeat_timeout.total_milliseconds <= 65535
    ):
        raise EsphomeError(
            f"canopen: the heartbeat_timeout of node 0x{config[CONF_NODE_ID]:02X} is "
            f"{heartbeat_timeout.total_milliseconds} ms, it must be 1 to 65535 ms (validate it with canopen.UINT16_MS)"
        )
    cg.add_define("USE_CANOPEN_EMCY")
    if sdo:
        enable_sdo_client()
    if nmt:
        enable_nmt_master()
    if heartbeat_timeout is not None:
        _get_data().monitoring_hubs.add(str(config[CONF_CANOPEN_ID]))
        hub = await cg.get_variable(config[CONF_CANOPEN_ID])
        _monitor_node(hub, config[CONF_NODE_ID], heartbeat_timeout)


CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(
        CONF_ON_NODE_EVENT,
        "add_on_node_event_callback",
        [(cg.uint8, "node_id"), (NodeEvent, "event"), (NMTState, "state")],
    ),
    automation.CallbackAutomation(
        CONF_ON_NMT_STATE_CHANGE,
        "add_on_nmt_state_callback",
        [(NMTState, "state")],
    ),
    automation.CallbackAutomation(
        CONF_ON_HEARTBEAT,
        "add_on_heartbeat_callback",
        [(cg.uint8, "node_id"), (NMTState, "state")],
    ),
    automation.CallbackAutomation(
        CONF_ON_EMCY,
        "add_on_emcy_callback",
        [
            (cg.uint8, "node_id"),
            # by value: actions that store their arguments (std::tuple) can't hold a reference
            (Emergency, "emergency"),
        ],
    ),
)


# 0x1016 (consumer timeout) and response_timeout hold uint16 ms
UINT16_MS = cv.All(
    cv.positive_time_period_milliseconds,
    cv.Range(min=cv.TimePeriod(milliseconds=1), max=cv.TimePeriod(milliseconds=65535)),
)

# 0x1017, sent from loop() (every 16 ms by default): a shorter producer time couldn't be kept
HEARTBEAT_INTERVAL = cv.All(UINT16_MS, cv.Range(min=cv.TimePeriod(milliseconds=100)))

# 0x1018; vendor ids are assigned by CiA
IDENTITY_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_VENDOR_ID, default=0): cv.hex_uint32_t,
        cv.Optional(CONF_PRODUCT_CODE, default=0): cv.hex_uint32_t,
        cv.Optional(CONF_REVISION_NUMBER, default=0): cv.hex_uint32_t,
        cv.Optional(CONF_SERIAL_NUMBER, default=0): cv.hex_uint32_t,
    }
)

# options of a CANopen node, not allowed without node_id
NODE_OPTIONS = (
    CONF_HEARTBEAT_INTERVAL,
    CONF_HEARTBEAT_CLIENTS,
    CONF_ON_NODE_EVENT,
    CONF_NMT_STARTUP,
    CONF_ON_NMT_STATE_CHANGE,
    CONF_IDENTITY,
    CONF_DEVICE_NAME,
    CONF_HARDWARE_VERSION,
    CONF_SOFTWARE_VERSION,
    CONF_SDO_BLOCK_SIZE,
    CONF_NMT_MASTER,
)


def validate_client_only_options(config: Any) -> Any:
    """Without node_id the hub is an SDO client only: no node options. Runs on the raw config, before the schema
    fills in the node options' defaults."""
    if not isinstance(config, dict) or CONF_NODE_ID in config:
        return config
    for key in NODE_OPTIONS:
        if key in config:
            raise cv.Invalid(
                f"{key} needs a CANopen node: set node_id (without it the hub is an SDO client only)",
                path=[key],
            )
    return config


def validate_client_only(config: ConfigType) -> ConfigType:
    """Without node_id the SDO client can't be turned off, and the node options' defaults are dropped, so the
    validated config validates again."""
    if CONF_NODE_ID in config:
        return config
    if config.get(CONF_SDO_CLIENT) is False:
        raise cv.Invalid(
            "sdo_client: false without node_id leaves nothing to run: the hub without node_id is an SDO client only",
            path=[CONF_SDO_CLIENT],
        )
    return {key: value for key, value in config.items() if key not in NODE_OPTIONS}


HB_CLIENT_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NODE_ID): NODE_ID,
        cv.Required(CONF_TIMEOUT): UINT16_MS,
    }
)


def validate_heartbeat_clients(config: ConfigType) -> ConfigType:
    for client in config[CONF_HEARTBEAT_CLIENTS]:
        if client[CONF_NODE_ID] == config.get(CONF_NODE_ID):
            raise cv.Invalid(
                f"heartbeat_clients: node_id 0x{client[CONF_NODE_ID]:02X} is this node's own id"
            )
    return config


CONFIG_SCHEMA = cv.All(
    validate_client_only_options,
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CANopenComponent),
            cv.GenerateID(CONF_CANBUS_ID): cv.use_id(CanbusComponent),
            # without node_id: SDO client only (see validate_client_only)
            cv.Optional(CONF_NODE_ID): NODE_ID,
            cv.Optional(CONF_HEARTBEAT_INTERVAL, "5000ms"): HEARTBEAT_INTERVAL,
            cv.Optional(CONF_HEARTBEAT_CLIENTS, []): cv.ensure_list(HB_CLIENT_SCHEMA),
            # events of the heartbeat_clients nodes (online, offline, NMT changed, reset)
            cv.Optional(CONF_ON_NODE_EVENT): automation.validate_automation({}),
            # every heartbeat / EMCY frame on the bus, any node
            cv.Optional(CONF_ON_HEARTBEAT): automation.validate_automation({}),
            cv.Optional(CONF_ON_EMCY): automation.validate_automation({}),
            cv.Optional(CONF_RESPONSE_TIMEOUT, "500ms"): UINT16_MS,
            # SDO client: unset = compiled in if something uses it; true = always (e.g. for lambdas); false = never
            # (an error if something uses it). Firmware-wide: one value for all canopen hubs.
            cv.Optional(CONF_SDO_CLIENT): cv.boolean,
            # NMT master (send_nmt()): compiled in for canopen.nmt actions; true = also without them (for lambdas).
            # Firmware-wide.
            cv.Optional(CONF_NMT_MASTER): cv.boolean,
            # SDO server block transfer, see enable_sdo_block(); without it segmented only. Firmware-wide: the
            # same on every canopen node
            cv.Optional(CONF_SDO_BLOCK_SIZE): cv.int_range(min=1, max=127),
            # pre_operational: until an NMT master (or set_nmt_state()) starts the node
            cv.Optional(CONF_NMT_STARTUP, default="operational"): cv.one_of(
                "operational", "pre_operational", lower=True
            ),
            # our own NMT state
            cv.Optional(CONF_ON_NMT_STATE_CHANGE): automation.validate_automation({}),
            cv.Optional(CONF_IDENTITY, default={}): IDENTITY_SCHEMA,
            # 0x1008 (default: the node's name), 0x1009, 0x100A (default: the ESPHome version)
            cv.Optional(CONF_DEVICE_NAME): cv.string,
            cv.Optional(CONF_HARDWARE_VERSION): cv.string,
            cv.Optional(CONF_SOFTWARE_VERSION): cv.string,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    validate_heartbeat_clients,
    validate_client_only,
)


def _final_validate(config: ConfigType) -> ConfigType:
    for other in fv.full_config.get().get(DOMAIN, []):
        # CANopenNode build flags (enable_sdo_block()): one value for the whole firmware
        if (
            CONF_SDO_BLOCK_SIZE in config
            and CONF_SDO_BLOCK_SIZE in other
            and other[CONF_SDO_BLOCK_SIZE] != config[CONF_SDO_BLOCK_SIZE]
        ):
            raise cv.Invalid(
                f"sdo_block_size applies to every canopen node of the firmware: {config[CONF_SDO_BLOCK_SIZE]} "
                f"here, {other[CONF_SDO_BLOCK_SIZE]} on canopen {other[CONF_ID]}",
                path=[CONF_SDO_BLOCK_SIZE],
            )
        # the SDO client is compiled for the whole firmware (enable_sdo_client())
        if config.get(CONF_SDO_CLIENT) is False and (
            other.get(CONF_SDO_CLIENT) is True or CONF_NODE_ID not in other
        ):
            raise cv.Invalid(
                f"sdo_client applies to every canopen hub of the firmware: false here, but canopen {other[CONF_ID]} "
                + (
                    "has sdo_client: true"
                    if CONF_NODE_ID in other
                    else "has no node_id (SDO client only)"
                ),
                path=[CONF_SDO_CLIENT],
            )
        if (
            other[CONF_ID] == config[CONF_ID]
            or other[CONF_CANBUS_ID] != config[CONF_CANBUS_ID]
        ):
            continue
        # nodes on the same canbus receive each other's frames: their ids must differ, as on any CANopen bus
        if CONF_NODE_ID in config and other.get(CONF_NODE_ID) == config[CONF_NODE_ID]:
            raise cv.Invalid(
                f"node_id 0x{config[CONF_NODE_ID]:02X} is also used by canopen {other[CONF_ID]} on the same canbus",
                path=[CONF_NODE_ID],
            )
        # their SDO clients would use the same COB-IDs, and a reply would end both clients' requests
        if CONF_NODE_ID not in config and CONF_NODE_ID not in other:
            raise cv.Invalid(
                f"canopen {other[CONF_ID]} on the same canbus has no node_id either: one SDO client only hub "
                "per canbus",
                path=[CONF_CANBUS_ID],
            )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


def add_canopennode_library() -> None:
    """Add the CANopenNode library (also used by the C++ unit tests).

    Its target header (CO_driver_target.h) is in the library itself, so no include path is needed.
    """
    if CORE.is_esp32:
        esp32.add_idf_component(name="esphome/canopennode", ref=CANOPENNODE_VERSION)
    else:
        cg.add_library("esphome/CANopenNode", CANOPENNODE_VERSION)


async def to_code(config: ConfigType) -> None:
    add_canopennode_library()
    if _enable_once("final_build_flags"):
        CORE.add_job(_final_build_flags)

    canbus = await cg.get_variable(config[CONF_CANBUS_ID])
    var = cg.new_Pvariable(
        config[CONF_ID], canbus, config.get(CONF_NODE_ID, NO_NODE_ID)
    )
    cg.add(table_setup := cg.RawStatement(""))
    _get_data().table_setup[str(config[CONF_ID])] = table_setup
    await cg.register_component(var, config)
    # other nodes on this canbus: a ring in config order (each call closes it again)
    local = _get_data().local_nodes.setdefault(str(config[CONF_CANBUS_ID]), [])
    if local:
        # the queue between local nodes (and its code) only with two or more on a canbus
        cg.add_define("USE_CANOPEN_LOCAL_NODES")
        cg.add(local[-1].set_next_local(var))
        cg.add(var.set_next_local(local[0]))
    local.append(var)
    cg.add(var.set_response_timeout(config[CONF_RESPONSE_TIMEOUT]))
    if CONF_ON_HEARTBEAT in config:
        cg.add_define("USE_CANOPEN_HEARTBEAT")
    if CONF_ON_EMCY in config:
        cg.add_define("USE_CANOPEN_EMCY")
    if CONF_NODE_ID not in config or config.get(CONF_SDO_CLIENT):
        enable_sdo_client()
    if CONF_NODE_ID not in config:
        # SDO client only: the node options' defaults don't apply (validate_client_only_options rejects them)
        await automation.build_callback_automations(var, config, CALLBACK_AUTOMATIONS)
        return
    # the node part of the hub (CO_CANopenInit(), CO_process()): without any hub with a node id it isn't compiled,
    # so CANopenNode's NMT, heartbeat, EMCY and SDO server aren't linked
    cg.add_define("USE_CANOPEN_NODE")
    if config.get(CONF_NMT_MASTER):
        enable_nmt_master()
    cg.add(var.set_heartbeat_interval(config[CONF_HEARTBEAT_INTERVAL]))
    if config[CONF_NMT_STARTUP] != "operational":
        cg.add(var.set_start_operational(False))
    if CONF_SDO_BLOCK_SIZE in config:
        enable_sdo_block(config[CONF_SDO_BLOCK_SIZE])
    identity = config[CONF_IDENTITY]
    cg.add(
        var.set_identity(
            identity[CONF_VENDOR_ID],
            identity[CONF_PRODUCT_CODE],
            identity[CONF_REVISION_NUMBER],
            identity[CONF_SERIAL_NUMBER],
        )
    )
    cg.add_optional(var.set_device_name, config.get(CONF_DEVICE_NAME))
    cg.add_optional(var.set_hardware_version, config.get(CONF_HARDWARE_VERSION))
    cg.add_optional(var.set_software_version, config.get(CONF_SOFTWARE_VERSION))
    for client in config[CONF_HEARTBEAT_CLIENTS]:
        _monitor_node(var, client[CONF_NODE_ID], client[CONF_TIMEOUT])

    await automation.build_callback_automations(var, config, CALLBACK_AUTOMATIONS)


def validate_sdo_value(config: ConfigType) -> ConfigType:
    value = config[CONF_VALUE]
    if isinstance(value, int):
        bits = 8 * config[CONF_SIZE]
        if not -(1 << (bits - 1)) <= value < (1 << bits):
            raise cv.Invalid(
                f"value {value} doesn't fit in {config[CONF_SIZE]} byte(s)"
            )
    return config


SDO_ACTION_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(CANopenComponent),
        cv.Required(CONF_NODE_ID): cv.templatable(cv.int_range(min=1, max=127)),
        cv.Required(CONF_INDEX): cv.templatable(cv.hex_uint16_t),
        cv.Optional(CONF_SUBINDEX, default=0): cv.templatable(cv.hex_uint8_t),
        cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
    }
)


_ADDRESS = (
    (CONF_NODE_ID, cg.uint8),
    (CONF_INDEX, cg.uint16),
    (CONF_SUBINDEX, cg.uint8),
)


async def _automation_fn(
    config: ConfigType, key: str, fn_args: TemplateArgsType
) -> MockObj:
    """The static function running the automation under ``key``, or nullptr."""
    if (conf := config.get(key)) is None:
        return cg.nullptr
    return await automation.build_trigger_callback(fn_args, conf, params=fn_args)


async def _sdo_action_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
    *,
    request: Callable[[MockObj], MockObj],
    keys: tuple[tuple[str, MockObj], ...],
    reply: MockObj,
    on_ok: str,
    on_ok_args: TemplateArgsType,
) -> MockObj:
    """``request(parent)(<keys>, size, reply<on_ok, on_error>, nullptr)``."""
    enable_sdo_client()
    values = [
        await automation.call_user_lambda(value, args, type_)
        if cg.is_template(value := config[key])
        else cg.safe_exp(value)
        for key, type_ in keys
    ]
    ok_fn = await _automation_fn(config, on_ok, on_ok_args)
    error_fn = await _automation_fn(
        config, CONF_ON_ERROR, [(SDOResult, "result"), (cg.uint32, "abort_code")]
    )
    callback = cg.nullptr
    if ok_fn is not cg.nullptr or error_fn is not cg.nullptr:
        callback = reply.template(ok_fn, error_fn)
    hub = automation.parent_ref(await cg.get_variable(config[CONF_ID]))
    statement = cg.statement(
        request(hub)(*values, config[CONF_SIZE], callback, cg.nullptr)
    )
    return automation.apply_statements_action(
        action_id, template_arg, args, [str(statement)]
    )


SDO_WRITE_SCHEMA = cv.All(
    SDO_ACTION_SCHEMA.extend(
        {
            cv.Required(CONF_VALUE): cv.templatable(
                cv.int_range(min=-(1 << 31), max=(1 << 32) - 1)
            ),
            cv.Optional(CONF_SIZE, default=4): cv.one_of(1, 2, 4, int=True),
            cv.Optional(CONF_ON_SUCCESS): automation.validate_automation(single=True),
        }
    ),
    validate_sdo_value,
)


@automation.register_action(
    "canopen.sdo_write", automation.ApplyAction, SDO_WRITE_SCHEMA, synchronous=True
)
async def sdo_write_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    return await _sdo_action_to_code(
        config,
        action_id,
        template_arg,
        args,
        request=lambda hub: hub.write_sdo,
        keys=(*_ADDRESS, (CONF_VALUE, cg.uint32)),
        reply=ns.sdo_write_reply,
        on_ok=CONF_ON_SUCCESS,
        on_ok_args=[],
    )


NMT_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(CANopenComponent),
        # 0 = all nodes
        cv.Required(CONF_NODE_ID): cv.templatable(cv.int_range(min=0, max=127)),
        cv.Required(CONF_COMMAND): cv.enum(NMT_COMMANDS, lower=True),
    }
)


_nmt_builder = automation.apply_action_builder(
    "canopen.nmt",
    NMT_SCHEMA,
    automation.ApplyCall(
        "send_nmt({}, {})", ((CONF_NODE_ID, cg.uint8), (CONF_COMMAND, NMTCommand))
    ),
)


@automation.register_action(
    "canopen.nmt", automation.ApplyAction, NMT_SCHEMA, synchronous=True
)
async def nmt_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    hub_id = config[CONF_ID]
    for hub in _hub_configs():
        if hub[CONF_ID] == hub_id and CONF_NODE_ID not in hub:
            raise EsphomeError(
                f"canopen.nmt needs a CANopen node: canopen {hub_id} has no node_id (SDO client only)"
            )
    enable_nmt_master()
    return await _nmt_builder(config, action_id, template_arg, args)


SDO_READ_SCHEMA = SDO_ACTION_SCHEMA.extend(
    {
        # 0 accepts any width up to 4 bytes
        cv.Optional(CONF_SIZE, default=0): cv.one_of(0, 1, 2, 4, int=True),
        cv.Optional(CONF_ON_VALUE): automation.validate_automation(single=True),
    }
)


@automation.register_action(
    "canopen.sdo_read", automation.ApplyAction, SDO_READ_SCHEMA, synchronous=True
)
async def sdo_read_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    return await _sdo_action_to_code(
        config,
        action_id,
        template_arg,
        args,
        request=lambda hub: hub.read_sdo,
        keys=_ADDRESS,
        reply=ns.sdo_read_reply,
        on_ok=CONF_ON_VALUE,
        on_ok_args=[(cg.uint32, "x")],
    )

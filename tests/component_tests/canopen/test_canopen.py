"""Tests for the canopen component."""

from collections.abc import Callable
import logging
from pathlib import Path

import pytest

from esphome.components.canopen import (
    CONFIG_SCHEMA,
    SDO_WRITE_SCHEMA,
    _pdo_build_flag,
    enable_sdo_block,
)
from esphome.config import read_config
import esphome.config_validation as cv
from esphome.core import CORE, EsphomeError

from ..helpers import get_define_value


def _config(**kwargs):
    return {"canbus_id": "can_bus", "node_id": 0x10, **kwargs}


def test_codegen(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Heartbeat clients become monitor_node() calls, triggers become callbacks."""
    main_cpp = generate_main(component_config_path("canopen.yaml"))

    assert "canopen::CANopenComponent(can_bus, 16)" in main_cpp
    assert "canopen_node->set_heartbeat_interval(2000);" in main_cpp
    assert "canopen_node->monitor_node(1, 3000);" in main_cpp
    assert "canopen_node->monitor_node(2, 500);" in main_cpp
    # sized by the hub's heartbeat clients
    assert get_define_value("ESPHOME_CANOPEN_HEARTBEAT_CLIENTS") == "2"
    assert "canopen_node->set_start_operational(false);" in main_cpp
    for callback in (
        "add_on_nmt_state_callback",
        "add_on_node_event_callback",
        "add_on_heartbeat_callback",
        "add_on_emcy_callback",
    ):
        assert f"canopen_node->{callback}(" in main_cpp
    defines = {define.name for define in CORE.defines}
    assert {"USE_CANOPEN_HEARTBEAT", "USE_CANOPEN_EMCY"} <= defines
    # no component declares OD handlers: the code linking them isn't compiled
    assert "USE_CANOPEN_OD_HANDLERS" not in defines
    assert "canopen_node->set_response_timeout(500);" in main_cpp
    # identity: unset fields are 0; device name / software version keep their C++ defaults
    assert "canopen_node->set_identity(0x12345678, 0x2A, 0x00, 0x00);" in main_cpp
    assert 'canopen_node->set_hardware_version("rev B");' in main_cpp
    # 0x1009 is counted only with a hardware_version
    assert "static canopen::OdTable<7, 1, 3, 12, 0> " in main_cpp
    assert "set_device_name(" not in main_cpp
    assert "set_software_version(" not in main_cpp
    # sdo_write: a negative value is passed as is, write_sdo() masks it to `size` bytes; no on_success: nullptr
    assert (
        "::canopen_node->write_sdo(1, 0x1017, 0x00, -1, 2, canopen::sdo_write_reply"
        "<nullptr, esphome__lambdaaction_id_5__fn>, nullptr);"
    ) in main_cpp
    # SDO block transfer: the CANopenNode configuration and the define for dump_config()
    assert "-DCO_CONFIG_SDO_SRV=0x06" in CORE.build_flags
    # the buffer is CANopenNode's default for the block size
    assert not any(
        f.startswith("-DCO_CONFIG_SDO_SRV_BUFFER_SIZE") for f in CORE.build_flags
    )
    assert "-DCO_CONFIG_SDO_SRV_BLKSIZE=16" in CORE.build_flags
    assert "-DCO_CONFIG_CRC16=0x03" in CORE.build_flags  # enabled, ours
    defines = {d.name: str(d.value) for d in CORE.defines}
    assert defines["CANOPEN_SDO_BLOCK_SIZE"] == "16"
    # canopen.nmt: no action class, a static function calling the hub
    assert (
        "canopen_node->send_nmt(1, canopen::NMTCommand::NMT_COMMAND_PRE_OPERATIONAL);"
        in main_cpp
    )


# the hub's own entries for own_od.yaml (a hardware version, a monitored node, the SDO client, 1 RPDO + 1 TPDO with
# storage); the same numbers as OWN_* in tests/components/canopen/od_test.cpp, whose table they must fill exactly
OWN_VARS, OWN_ARRAYS, OWN_RECORDS, OWN_RECORD_SUBS = 7, 5, 5, 21


def test_own_od_matches_gtest(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Codegen sizes the hub's own entries as the HubOwnEntriesFillTheTable gtest found them."""
    main_cpp = generate_main(component_config_path("own_od.yaml"))
    # plus the profile's request_od(): a record of 2 subs and a handler
    assert (
        f"static canopen::OdTable<{OWN_VARS}, {OWN_ARRAYS}, {OWN_RECORDS + 1}, {OWN_RECORD_SUBS + 2}, 1> "
        in main_cpp
    )


def test_defaults() -> None:
    config = CONFIG_SCHEMA(_config())
    assert config["heartbeat_interval"].total_milliseconds == 5000
    assert config["heartbeat_clients"] == []
    assert config["nmt_startup"] == "operational"
    assert "sdo_block_size" not in config  # segmented only
    assert config["identity"] == {
        "vendor_id": 0,
        "product_code": 0,
        "revision_number": 0,
        "serial_number": 0,
    }


@pytest.mark.parametrize("node_id", [0, 128])
def test_node_id_range(node_id: int) -> None:
    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA(_config(node_id=node_id))


def test_heartbeat_client_own_node_id() -> None:
    with pytest.raises(cv.Invalid, match="node_id 0x10 is this node.s own id"):
        CONFIG_SCHEMA(_config(heartbeat_clients=[{"node_id": 0x10, "timeout": "1s"}]))


@pytest.mark.parametrize(("timeout", "valid"), [("65535ms", True), ("65536ms", False)])
def test_heartbeat_client_timeout_fits_uint16(timeout: str, valid: bool) -> None:
    """0x1016 stores the consumer timeout as uint16 milliseconds."""
    config = _config(heartbeat_clients=[{"node_id": 0x01, "timeout": timeout}])
    if valid:
        CONFIG_SCHEMA(config)
    else:
        with pytest.raises(cv.Invalid, match="at most"):
            CONFIG_SCHEMA(config)


@pytest.mark.parametrize(("timeout", "valid"), [("65535ms", True), ("65536ms", False)])
def test_response_timeout_fits_uint16(timeout: str, valid: bool) -> None:
    config = {"canbus_id": "can_bus", "response_timeout": timeout}
    if valid:
        CONFIG_SCHEMA(config)
    else:
        with pytest.raises(cv.Invalid, match="at most"):
            CONFIG_SCHEMA(config)


@pytest.mark.parametrize(
    ("interval", "error"),
    [("99ms", "at least"), ("100ms", None), ("65535ms", None), ("65536ms", "at most")],
)
def test_heartbeat_interval_range(interval: str, error: str | None) -> None:
    """At least 100 ms (the heartbeat is sent from loop()); 0x1017 holds uint16 milliseconds."""
    config = _config(heartbeat_interval=interval)
    if error is None:
        CONFIG_SCHEMA(config)
    else:
        with pytest.raises(cv.Invalid, match=error):
            CONFIG_SCHEMA(config)


SDO_WRITE = {"id": "canopen_node", "node_id": 1, "index": 0x1017}


@pytest.mark.parametrize(
    ("value", "size", "valid"),
    [
        (255, 1, True),
        (256, 1, False),
        (-128, 1, True),
        (-129, 1, False),
        (65535, 2, True),
        (0xFFFFFFFF, 4, True),
    ],
)
def test_sdo_write_value_fits_size(value: int, size: int, valid: bool) -> None:
    config = {**SDO_WRITE, "value": value, "size": size}
    if valid:
        SDO_WRITE_SCHEMA(config)
    else:
        with pytest.raises(cv.Invalid, match="doesn't fit"):
            SDO_WRITE_SCHEMA(config)


def test_register_node(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A profile gets the SDO client / NMT master it asks for and is monitored with its heartbeat_timeout."""
    main_cpp = generate_main(component_config_path("profile.yaml"))

    assert "fake_canopen_profile::FakeProfile(canopen_node, 33)" in main_cpp
    assert "fake_canopen_profile::FakeProfile(canopen_node, 34)" in main_cpp
    # merged with heartbeat_clients in monitor_node(); no heartbeat_timeout: not monitored
    assert "canopen_node->monitor_node(33, 3000);" in main_cpp
    assert "canopen_node->monitor_node(33, 1500);" in main_cpp
    assert "monitor_node(34" not in main_cpp
    # register_node() reserves a slot in the hub's consumer storage, like heartbeat_clients
    assert get_define_value("ESPHOME_CANOPEN_HEARTBEAT_CLIENTS") == "2"
    assert {
        "USE_CANOPEN_SDO_CLIENT",
        "USE_CANOPEN_NMT_MASTER",
        "USE_CANOPEN_PDO",
        "USE_CANOPEN_EMCY",  # on_node_emcy()
        "USE_CANOPEN_OD_HANDLERS",  # request_od(handlers=1)
    } <= _defines()
    # segmented only (block transfer is optional in servers, CANopenNode's client doesn't fall back)
    assert "-DCO_CONFIG_SDO_CLI=0x0B" in CORE.build_flags
    assert "-DCO_CONFIG_FIFO=0x01" in CORE.build_flags
    assert "-DCO_CONFIG_NMT=0x03" in CORE.build_flags
    assert "-DCO_CONFIG_PDO=0x402F" in CORE.build_flags
    # COB-IDs as configured (no predefined IDs that add the node id)
    assert "-DCO_RPDO_DEFAULT_CANID_COUNT=0" in CORE.build_flags
    assert "-DCO_TPDO_DEFAULT_CANID_COUNT=0" in CORE.build_flags
    # request_pdos(): one table per hub of the most PDOs any profile asked for, RPDOs first
    assert (
        "static canopen::PdoParams canopen__canopen_node_buffer__pstorage[4];"
        in main_cpp
    )
    assert (
        "canopen_node->set_pdo_table(canopen__canopen_node_buffer__pstorage, 1, 3);"
        in main_cpp
    )
    # the OD table: the hub's own entries (node, device information, 0x1016, 0x1280, 4 PDO records and mapping
    # arrays), plus the profiles' request_od() (a record of 2 subs and a handler each)
    od_table = "static canopen::OdTable<6, 5, 9, 35, 2> canopen__canopen_node_buffer_2__pstorage[1];"
    assert od_table in main_cpp
    # both set right after the hub is constructed: components may add entries and configure PDOs from codegen
    tables = main_cpp.index(
        "canopen_node->get_od().set_table(canopen__canopen_node_buffer_2__pstorage);"
    )
    assert (
        main_cpp.index("new(canopen_node) canopen::CANopenComponent(")
        < main_cpp.index("canopen_node->set_pdo_table(")
        < tables
        < main_cpp.index("new(drive) fake_canopen_profile::FakeProfile(")
    )


@pytest.mark.parametrize(
    ("rpdos", "tpdos", "flag"),
    [
        (False, False, "0x4020"),
        (True, False, "0x4025"),
        (False, True, "0x402A"),
        (True, True, "0x402F"),
    ],
)
def test_pdo_build_flag(rpdos: bool, tpdos: bool, flag: str) -> None:
    """CANopenNode's RPDO / TPDO code (enable and timers) is compiled only for the directions some hub uses."""
    assert _pdo_build_flag(rpdos, tpdos) == f"-DCO_CONFIG_PDO={flag}"


@pytest.mark.parametrize(
    ("yaml", "storage"), [("profile.yaml", False), ("profile_pdo_storage.yaml", True)]
)
def test_pdo_storage_only_when_asked(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    yaml: str,
    storage: bool,
) -> None:
    """0x1010 / 0x1011 (CANopenNode's CO_storage) are built only for request_pdos(storage=True)."""
    main_cpp = generate_main(component_config_path(yaml))
    assert "USE_CANOPEN_PDO" in _defines()
    assert ("USE_CANOPEN_PDO_STORAGE" in _defines()) == storage
    assert ("-DCO_CONFIG_STORAGE=0x01" in CORE.build_flags) == storage
    # each hub's stored parameters are its own
    assert ("canopen_node->set_pdo_storage_key(" in main_cpp) == storage


@pytest.mark.parametrize(
    ("yaml", "monitor"),
    [("canopen.yaml", True), ("profile.yaml", True), ("node.yaml", False)],
)
def test_node_monitor_only_when_used(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    yaml: str,
    monitor: bool,
) -> None:
    """The heartbeat consumer is built only for heartbeat_clients or register_node(heartbeat_timeout=...)."""
    generate_main(component_config_path(yaml))
    assert ("USE_CANOPEN_NODE_MONITOR" in _defines()) == monitor
    assert ("-DCO_CONFIG_HB_CONS=0" in CORE.build_flags) != monitor


@pytest.mark.parametrize(
    ("yaml", "warned"),
    [
        ("node_event_unmonitored.yaml", True),
        ("node_event_other_hub_monitors.yaml", True),
        ("canopen.yaml", False),
        # a profile's register_node(heartbeat_timeout=...) monitors its node too
        ("node_event_profile_monitors.yaml", False),
        ("node_event_profile_unmonitored.yaml", True),
    ],
)
def test_node_event_without_monitored_nodes(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    caplog: pytest.LogCaptureFixture,
    yaml: str,
    warned: bool,
) -> None:
    """on_node_event on a hub that monitors no node is warned about, even when another hub monitors one; nodes
    monitored through register_node() count."""
    with caplog.at_level(logging.WARNING):
        generate_main(component_config_path(yaml))
    assert ("on_node_event never fires" in caplog.text) == warned


def test_local_nodes(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Nodes on the same canbus are linked into a ring (each receives the others' frames), per canbus."""
    main_cpp = generate_main(component_config_path("local.yaml"))

    links = [
        line.strip() for line in main_cpp.splitlines() if "set_next_local(" in line
    ]
    # in order; the last call per node wins: a -> b -> c -> a
    assert links == [
        "node_a->set_next_local(node_b);",
        "node_b->set_next_local(node_a);",
        "node_b->set_next_local(node_c);",
        "node_c->set_next_local(node_a);",
    ]
    assert "node_d->set_next_local(" not in main_cpp
    assert "USE_CANOPEN_LOCAL_NODES" in _defines()


def test_single_node_has_no_local_queue(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """One node per canbus: the queue between local nodes isn't compiled."""
    main_cpp = generate_main(component_config_path("canopen.yaml"))
    assert "set_next_local(" not in main_cpp
    assert "USE_CANOPEN_LOCAL_NODES" not in _defines()


def test_local_nodes_same_id(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
) -> None:
    """Two nodes on one canbus can't share a node id."""
    CORE.config_path = component_config_path("local_same_id.yaml")
    assert read_config({}) is None
    assert "node_id 0x10 is also used by canopen" in capsys.readouterr().out


def test_client_only_hubs_same_bus(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
) -> None:
    """Two hubs without node_id on one canbus: their SDO clients would use the same COB-IDs."""
    CORE.config_path = component_config_path("client_only_same_bus.yaml")
    assert read_config({}) is None
    assert "one SDO client only hub per canbus" in capsys.readouterr().out


def test_client_only_hub_per_bus(component_config_path: Callable[[str], Path]) -> None:
    """Nodes and one hub without node_id per canbus are fine."""
    CORE.config_path = component_config_path("client_only_per_bus.yaml")
    assert read_config({}) is not None


def test_enable_sdo_block_prefers_configured_size() -> None:
    """A component's default block size doesn't override a node's sdo_block_size, whatever the order."""
    CORE.config = {"canopen": [{"node_id": 1}, {"node_id": 2, "sdo_block_size": 32}]}
    enable_sdo_block(16)
    assert "-DCO_CONFIG_SDO_SRV_BLKSIZE=32" in CORE.build_flags
    assert "-DCO_CONFIG_SDO_SRV_BLKSIZE=16" not in CORE.build_flags


def test_enable_sdo_block_bool_size() -> None:
    """A YAML `true` passes cv.int_range as a bool: the flags get the number."""
    CORE.config = {"canopen": [{"node_id": 1, "sdo_block_size": True}]}
    enable_sdo_block(16)
    assert "-DCO_CONFIG_SDO_SRV_BLKSIZE=1" in CORE.build_flags
    assert {d.name: str(d.value) for d in CORE.defines}["CANOPEN_SDO_BLOCK_SIZE"] == "1"


def test_sdo_block_only_when_requested(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Without sdo_block_size (or a component's enable_sdo_block()) the server is segmented only."""
    generate_main(component_config_path("node.yaml"))
    assert not any(flag.startswith("-DCO_CONFIG_SDO_SRV") for flag in CORE.build_flags)
    assert not any(flag.startswith("-DCO_CONFIG_CRC16") for flag in CORE.build_flags)
    assert "CANOPEN_SDO_BLOCK_SIZE" not in _defines()
    assert "USE_OTA_WITHOUT_MD5" not in _defines()


def test_ota_codegen(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("ota.yaml"))
    assert "canopen::CANopenOTAComponent()" in main_cpp
    assert "->set_canopen(canopen_node);" in main_cpp
    # block transfer at the default size: the hub's sdo_block_size isn't set
    assert "-DCO_CONFIG_SDO_SRV_BLKSIZE=16" in CORE.build_flags
    # the node's own entries (6 vars, 0x1018 and 0x1200 with 8 subs) plus the program download objects (4 records
    # of 2 subs, handlers on 0x1F50 / 0x1F51)
    assert "static canopen::OdTable<6, 0, 6, 16, 2> " in main_cpp
    # no MD5: the ESP8266 backend's image structure check is compiled in
    assert "USE_OTA_WITHOUT_MD5" in _defines()


def _defines() -> set[str]:
    return {define.name for define in CORE.defines}


@pytest.mark.parametrize(
    ("platform", "valid"),
    [
        ("esp32", True),
        ("esp8266", True),
        ("rp2", True),
        ("nrf52", False),
        ("ln882x", False),
        ("bk72xx", False),
        ("rtl87xx", False),
    ],
)
def test_ota_platforms(
    platform: str, valid: bool, monkeypatch: pytest.MonkeyPatch
) -> None:
    """Only where the OTA backend factory has a backend (nRF52 / Zephyr: none, the firmware wouldn't link), and not
    where a reset installs an unchecked image (the LibreTiny platforms)."""
    from esphome.components.canopen import ota as canopen_ota

    monkeypatch.setattr(type(CORE), "target_platform", property(lambda _: platform))
    if valid:
        assert canopen_ota._validate_platform({}) == {}
    else:
        with pytest.raises(cv.Invalid, match=f"not supported on {platform}"):
            canopen_ota._validate_platform({})


def test_client_only_codegen(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Without node_id the hub is an SDO client only: no node setters, the client compiled in."""
    main_cpp = generate_main(component_config_path("client_only.yaml"))
    assert "canopen::CANopenComponent(can_bus, 0)" in main_cpp
    assert "canopen_client->set_response_timeout(200);" in main_cpp
    assert "canopen_client->add_on_heartbeat_callback(" in main_cpp
    for setter in (
        "set_heartbeat_interval(",
        "set_identity(",
        "set_start_operational(",
    ):
        assert setter not in main_cpp
    # its OD is 0x1280 alone, and it has no PDOs
    assert "static canopen::OdTable<0, 0, 1, 4, 0> " in main_cpp
    assert "set_pdo_table(" not in main_cpp
    assert "USE_CANOPEN_SDO_CLIENT" in _defines()
    # no own node id: no local transfers
    assert "-DCO_CONFIG_SDO_CLI=0x03" in CORE.build_flags
    assert "-DCO_CONFIG_SDO_CLI_BUFFER_SIZE=7" in CORE.build_flags
    # no hub with a node id: the node part isn't compiled (nor linked from CANopenNode)
    assert "USE_CANOPEN_NODE" not in _defines()
    # the actions call the hub; without automations no reply function
    assert (
        "::canopen_client->read_sdo(32, 0x1018, 0x01, 4, canopen::sdo_read_reply"
        "<esphome__lambdaaction_id__fn, esphome__lambdaaction_id_2__fn>, nullptr);"
    ) in main_cpp
    assert (
        "::canopen_client->write_sdo(32, 0x2000, 0x00, 1, 1, nullptr, nullptr);"
        in main_cpp
    )


@pytest.mark.parametrize(
    "option",
    [
        {"heartbeat_interval": "1s"},
        {"heartbeat_clients": [{"node_id": 1, "timeout": "1s"}]},
        {"nmt_startup": "pre_operational"},
        {"identity": {"vendor_id": 1}},
        {"device_name": "x"},
        {"sdo_block_size": 16},
        {"nmt_master": True},
    ],
)
def test_client_only_rejects_node_options(option: dict) -> None:
    with pytest.raises(cv.Invalid, match="needs a CANopen node"):
        CONFIG_SCHEMA({"canbus_id": "can_bus", **option})


def test_client_only_sdo_client_false() -> None:
    with pytest.raises(cv.Invalid, match="sdo_client: false without node_id"):
        CONFIG_SCHEMA({"canbus_id": "can_bus", "sdo_client": False})


def test_client_only_defaults() -> None:
    """The node options get their defaults only with node_id."""
    config = CONFIG_SCHEMA({"canbus_id": "can_bus"})
    assert not set(config) & {
        "node_id",
        "heartbeat_interval",
        "nmt_startup",
        "identity",
    }
    config = CONFIG_SCHEMA(_config())
    assert config["heartbeat_interval"].total_milliseconds == 5000


@pytest.mark.parametrize(
    ("yaml", "message"),
    [
        ("client_only_ota.yaml", "ota canopen needs a CANopen node"),
        # each entry adds the same program download objects
        ("ota_twice.yaml", "Only one 'ota: - platform: canopen' per canopen component"),
        (
            "sdo_client_false_client_only.yaml",
            "sdo_client applies to every canopen hub of the firmware",
        ),
        # a profile can't drive the hub's own node id
        ("profile_own_id.yaml", "node_id 0x10 is the own id of canopen canopen_node"),
        # a CANopenNode build flag: one value for the firmware
        ("block_size_differs.yaml", "sdo_block_size applies to every canopen node"),
    ],
)
def test_invalid_config(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
    yaml: str,
    message: str,
) -> None:
    CORE.config_path = component_config_path(yaml)
    assert read_config({}) is None
    assert message in capsys.readouterr().out


@pytest.mark.parametrize(
    ("yaml", "message"),
    [
        ("client_only_nmt.yaml", "canopen.nmt needs a CANopen node"),
        (
            "sdo_client_false_used.yaml",
            "has sdo_client: false, but the SDO client is used",
        ),
        (
            "profile_timeout_too_long.yaml",
            "heartbeat_timeout of node 0x2A is 70000 ms, it must be 1 to 65535 ms",
        ),
        (
            "profile_timeout_zero.yaml",
            "heartbeat_timeout of node 0x21 is 0 ms, it must be 1 to 65535 ms",
        ),
    ],
)
def test_codegen_errors(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    yaml: str,
    message: str,
) -> None:
    with pytest.raises(EsphomeError, match=message):
        generate_main(component_config_path(yaml))


def test_sdo_client_auto(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A node compiles the client only if something uses it."""
    generate_main(component_config_path("node.yaml"))
    assert "USE_CANOPEN_SDO_CLIENT" not in _defines()


@pytest.mark.parametrize(
    ("yaml", "master"),
    [("nmt_master_true.yaml", True), ("node.yaml", False)],
)
def test_nmt_master_only_when_used(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    yaml: str,
    master: bool,
) -> None:
    """nmt_master: true compiles the NMT master without a canopen.nmt action (send_nmt() from lambdas)."""
    generate_main(component_config_path(yaml))
    assert ("USE_CANOPEN_NMT_MASTER" in _defines()) == master
    assert ("-DCO_CONFIG_NMT=0x03" in CORE.build_flags) == master


def test_sdo_client_true(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path("sdo_client_true.yaml"))
    assert "USE_CANOPEN_SDO_CLIENT" in _defines()
    assert "USE_CANOPEN_NODE" in _defines()
    # a node serves requests to its own id from its OD
    assert "-DCO_CONFIG_SDO_CLI=0x0B" in CORE.build_flags

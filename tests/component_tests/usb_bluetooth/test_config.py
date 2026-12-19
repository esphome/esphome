"""Tests for the usb_bluetooth configuration."""

from collections.abc import Callable
from pathlib import Path
import struct

import pytest

from esphome import config_validation as cv
from esphome.components import usb_bluetooth, usb_host
from esphome.components.esp32 import (
    VARIANT_ESP32,
    VARIANT_ESP32C3,
    VARIANT_ESP32C6,
    VARIANT_ESP32H4,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
)
from esphome.components.usb_bluetooth import realtek
from esphome.core import CORE
from esphome.final_validate import full_config
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable
from tests.component_tests.usb_host import set_variant

IDF = cv.Version(6, 1, 1)
DEFINE = "USE_USB_BLUETOOTH_REALTEK"


def write_firmware(directory: Path) -> None:
    """A small epatch v1 file for ROM versions 0 and 1 of an RTL8761, and a config file."""
    patches = [b"AAAA0000", b"BBBB1111"]
    table_end = realtek.EPATCH_HEADER_LEN + 8 * len(patches)
    fw = realtek.EPATCH_SIGNATURE + struct.pack("<IH", 1, len(patches))
    fw += struct.pack("<2H", 1, 2) + struct.pack("<2H", 8, 8)
    fw += struct.pack("<2I", table_end, table_end + 8) + b"".join(patches)
    # Project id 14, an RTL8761
    fw += bytes((14, 1, 0)) + realtek.EXTENSION_SIG
    (directory / "fw.bin").write_bytes(fw)
    (directory / "fw_config.bin").write_bytes(
        struct.pack("<IH", realtek.CONFIG_MAGIC, 2) + b"\x01\x02"
    )


def validate(*configs: ConfigType, usb_host: ConfigType | None = None) -> None:
    """Run the schema and the final validation over a list of entries."""
    entries = [usb_bluetooth.CONFIG_SCHEMA(config) for config in configs]
    full_config.get()["usb_bluetooth"] = entries
    full_config.get()["usb_host"] = usb_host or {}
    for entry in entries:
        usb_bluetooth.FINAL_VALIDATE_SCHEMA(entry)


@pytest.mark.parametrize(
    "variant",
    [
        VARIANT_ESP32H4,
        VARIANT_ESP32P4,
        VARIANT_ESP32S2,
        VARIANT_ESP32S3,
        VARIANT_ESP32S31,
    ],
)
def test_variants_with_a_usb_host_port_are_accepted(
    set_core_config: SetCoreConfigCallable, variant: str
) -> None:
    set_variant(set_core_config, variant, IDF)
    config = usb_bluetooth.CONFIG_SCHEMA({})
    # Any device with a Bluetooth controller interface
    assert config["vid"] == 0
    assert config["pid"] == 0


@pytest.mark.parametrize("variant", [VARIANT_ESP32, VARIANT_ESP32C3, VARIANT_ESP32C6])
def test_variants_without_a_usb_host_port_are_refused(
    set_core_config: SetCoreConfigCallable, variant: str
) -> None:
    set_variant(set_core_config, variant, IDF)
    with pytest.raises(cv.Invalid, match="only available on"):
        usb_bluetooth.CONFIG_SCHEMA({})


@pytest.mark.parametrize(
    "configs",
    [
        ({"id": "a"}, {"id": "b"}),
        ({"id": "a"}, {"id": "b", "vid": 0x0A12, "pid": 0x0001}),
        (
            {"id": "a", "vid": 0x0A12, "pid": 0x0001},
            {"id": "b", "vid": 0x0A12, "pid": 0x0001},
        ),
    ],
)
def test_entries_that_could_take_the_same_dongle_are_refused(
    set_core_config: SetCoreConfigCallable, configs: tuple[ConfigType, ...]
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, IDF)
    with pytest.raises(cv.Invalid, match="USB configs overlap"):
        validate(*configs)


@pytest.mark.parametrize(
    "configs",
    [
        (
            {"id": "a", "vid": 0x2357, "pid": 0x0604},
            {"id": "b", "vid": 0x0A12, "pid": 0x0001},
        ),
        (
            {"id": "a", "vid": 0x0A12, "pid": 0x0001, "product": "left"},
            {"id": "b", "vid": 0x0A12, "pid": 0x0001, "product": "right"},
        ),
    ],
)
def test_entries_for_different_dongles_are_accepted(
    set_core_config: SetCoreConfigCallable, configs: tuple[ConfigType, ...]
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, IDF)
    validate(*configs)


@pytest.mark.parametrize(
    ("usb_host", "accepted"),
    [
        ({}, True),
        ({"max_transfer_requests": 3}, False),
        ({"max_transfer_requests": 4}, True),
    ],
)
def test_usb_host_needs_four_transfer_requests(
    set_core_config: SetCoreConfigCallable, usb_host: ConfigType, accepted: bool
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, IDF)
    if accepted:
        validate({}, usb_host=usb_host)
    else:
        with pytest.raises(cv.Invalid, match="max_transfer_requests of 4 or more"):
            validate({}, usb_host=usb_host)


def test_every_entry_becomes_a_usb_client(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main = generate_main(component_config_path("usb_bluetooth.yaml"))
    for name in ("usb_bt_tp_link", "usb_bt_csr"):
        assert f"static usb_bluetooth::USBBluetooth *const {name} " in main
        assert f"App.register_component_({name}, " in main
    # vid, pid
    assert "new(usb_bt_tp_link) usb_bluetooth::USBBluetooth(0x2357, 0x604);" in main
    assert "new(usb_bt_csr) usb_bluetooth::USBBluetooth(0xA12, 0x01);" in main
    # The product filter is a UTF-16 literal, the encoding of the USB string descriptors
    assert 'usb_bt_csr->set_product_filter(u"CSR8510 A10");' in main
    # usb_host is loaded without being configured
    assert "usb_host::USBHost();" in main
    assert DEFINE not in {define.name for define in CORE.defines}
    assert "set_vendor_setup" not in main


@pytest.mark.parametrize(
    ("realtek_config", "match"),
    [
        ({}, "required key not provided"),
        ({"firmware_config": "fw_config.bin"}, "required key not provided"),
        ({"firmware": "missing.bin"}, "Could not find file"),
        ({"firmware": "other.bin"}, "firmware: no Realtech or RTBTCore"),
        (
            {"firmware": "fw.bin", "firmware_config": "fw.bin"},
            "not a Realtek config file",
        ),
    ],
)
def test_realtek_firmware_is_checked(
    tmp_path: Path,
    set_core_config: SetCoreConfigCallable,
    realtek_config: ConfigType,
    match: str,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, IDF)
    CORE.config_path = tmp_path / "test.yaml"
    write_firmware(tmp_path)
    (tmp_path / "other.bin").write_bytes(b"Not a firmware file")
    with pytest.raises(cv.Invalid, match=match):
        usb_bluetooth.CONFIG_SCHEMA({"realtek": realtek_config})


@pytest.mark.parametrize(
    ("packet_size", "with_realtek", "accepted"),
    [
        (None, False, True),
        (None, True, False),
        (256, True, False),
        (512, True, True),
        (1024, True, True),
    ],
)
def test_realtek_needs_a_max_packet_size_of_512(
    tmp_path: Path,
    set_core_config: SetCoreConfigCallable,
    packet_size: int | None,
    with_realtek: bool,
    accepted: bool,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, IDF)
    CORE.config_path = tmp_path / "test.yaml"
    write_firmware(tmp_path)
    if packet_size is not None:
        usb_host.CONFIG_SCHEMA({usb_host.CONF_MAX_PACKET_SIZE: packet_size})
        CORE.data.setdefault(usb_host.DOMAIN, {})[usb_host.CONF_MAX_PACKET_SIZE] = (
            packet_size
        )
    config = {"realtek": {"firmware": "fw.bin"}} if with_realtek else {}
    if accepted:
        validate(config)
    else:
        with pytest.raises(cv.Invalid, match="max_packet_size to 512"):
            validate(config)


def test_realtek_firmware_is_stored_once_and_attached(
    tmp_path: Path, generate_main: Callable[[str | Path], str]
) -> None:
    write_firmware(tmp_path)
    path = tmp_path / "test.yaml"
    entry = (
        "    realtek:\n"
        "      id: {id}\n"
        "      firmware: fw.bin\n"
        "      firmware_config: fw_config.bin\n"
    )
    path.write_text(
        "esphome:\n  name: test\n\n"
        "esp32:\n  variant: esp32p4\n  framework:\n    type: esp-idf\n\n"
        "usb_host:\n  max_packet_size: 512\n\n"
        "usb_bluetooth:\n"
        "  - id: bt_a\n    vid: 0x2357\n    pid: 0x0604\n"
        + entry.format(id="rtl_a")
        + "  - id: bt_b\n    vid: 0x0BDA\n    pid: 0x8771\n"
        + entry.format(id="rtl_b")
    )
    main = generate_main(path)
    assert DEFINE in {define.name for define in CORE.defines}
    for bt, rtl in (("bt_a", "rtl_a"), ("bt_b", "rtl_b")):
        assert main.count(f"{rtl}->set_firmware_storage(") == 1
        # One image per ROM version
        assert main.count(f"{rtl}->add_firmware({0x8761}, ") == 2
        assert f"{bt}->set_vendor_setup({rtl});" in main
    # Both entries share the two arrays
    assert main.count("static constexpr uint8_t") == 2

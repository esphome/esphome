"""Tests for the usb_bluetooth configuration."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components import usb_bluetooth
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
from esphome.final_validate import full_config
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable
from tests.component_tests.usb_host import set_variant

IDF = cv.Version(6, 1, 1)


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

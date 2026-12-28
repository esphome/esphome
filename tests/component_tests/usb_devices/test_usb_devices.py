"""Tests for the usb_devices component."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components import usb_devices
from esphome.components.usb_devices import text_sensor as usb_devices_text_sensor
from esphome.config import read_config
from esphome.const import CONF_NAME
from esphome.core import CORE

SLOT_DEFINE = "USB_DEVICES_SLOT_COUNT"
MAX_DEFINE = "USB_DEVICES_MAX_DEVICES"


def _define_values(name: str) -> list[str]:
    return [str(d.value) for d in CORE.defines if d.name == name]


def _slot_counts() -> list[str]:
    return _define_values(SLOT_DEFINE)


def test_entities_are_registered(generate_main: Callable[[str], str]) -> None:
    main_cpp = generate_main("tests/component_tests/usb_devices/usb_devices.yaml")
    assert "usb_devices_1->set_count_sensor(" in main_cpp
    assert "usb_devices_1->set_host_channels_text_sensor(" in main_cpp
    assert main_cpp.count("usb_devices_1->register_device_text_sensor(") == 3
    assert _slot_counts() == ["3"]
    assert _define_values(MAX_DEFINE) == ["8"]


def test_hub_without_entities(generate_main: Callable[[str], str]) -> None:
    main_cpp = generate_main(
        "tests/component_tests/usb_devices/usb_devices_hub_only.yaml"
    )
    assert "App.register_component_(usb_devices_usbdevices_id" in main_cpp
    assert "register_device_text_sensor" not in main_cpp
    assert _slot_counts() == ["0"]


def test_host_channels_without_devices(generate_main: Callable[[str], str]) -> None:
    main_cpp = generate_main(
        "tests/component_tests/usb_devices/usb_devices_host_channels_only.yaml"
    )
    assert "usb_devices_1->set_host_channels_text_sensor(" in main_cpp
    assert "register_device_text_sensor" not in main_cpp
    assert _slot_counts() == ["0"]


def _devices(slots: int) -> list[dict[str, str]]:
    return [{CONF_NAME: f"USB Device {i + 1}"} for i in range(slots)]


DEVICES_SCHEMA = usb_devices_text_sensor.DEVICES_SCHEMA


@pytest.mark.parametrize("slots", [1, 16])
def test_device_slot_limits_accepted(slots: int) -> None:
    assert len(DEVICES_SCHEMA(_devices(slots))) == slots


@pytest.mark.parametrize("slots", [0, 17])
def test_device_slot_limits_rejected(slots: int) -> None:
    with pytest.raises(cv.Invalid):
        DEVICES_SCHEMA(_devices(slots))


@pytest.mark.parametrize(
    ("config", "expected"),
    [({}, 8), ({"max_devices": 1}, 1), ({"max_devices": 16}, 16)],
)
def test_max_devices_accepted(config: dict[str, int], expected: int) -> None:
    assert usb_devices.CONFIG_SCHEMA(config)[usb_devices.CONF_MAX_DEVICES] == expected


@pytest.mark.parametrize("max_devices", [0, 17])
def test_max_devices_rejected(max_devices: int) -> None:
    with pytest.raises(cv.Invalid):
        usb_devices.CONFIG_SCHEMA({usb_devices.CONF_MAX_DEVICES: max_devices})


@pytest.mark.parametrize(
    ("config_file", "message"),
    [
        (
            "usb_devices_too_many_slots.yaml",
            "3 device slots configured, but max_devices is 2",
        ),
        (
            "usb_devices_too_many_slots_split.yaml",
            "4 device slots configured, but max_devices is 2",
        ),
    ],
)
def test_more_slots_than_max_devices_rejected(
    config_file: str, message: str, capsys: pytest.CaptureFixture[str]
) -> None:
    CORE.config_path = Path("tests/component_tests/usb_devices") / config_file
    assert read_config({}) is None
    assert message in capsys.readouterr().out


def test_host_channels_without_device_slots_pass_the_slot_check() -> None:
    CORE.config_path = Path(
        "tests/component_tests/usb_devices/usb_devices_host_channels_only.yaml"
    )
    assert read_config({}) is not None


def test_text_sensor_needs_an_entity() -> None:
    with pytest.raises(cv.Invalid, match="at least one"):
        usb_devices_text_sensor.CONFIG_SCHEMA({})


@pytest.mark.parametrize(
    "config_file",
    [
        "usb_devices_two_count_sensors.yaml",
        "usb_devices_two_count_sensors_default_id.yaml",
    ],
)
def test_second_sensor_entry_rejected(
    config_file: str, capsys: pytest.CaptureFixture[str]
) -> None:
    CORE.config_path = Path("tests/component_tests/usb_devices") / config_file
    assert read_config({}) is None
    assert (
        "Only one usb_devices sensor platform entry is allowed per hub"
        in capsys.readouterr().out
    )

"""Tests for the usb_devices component."""

from collections.abc import Callable

import pytest

from esphome import config_validation as cv
from esphome.components.usb_devices import text_sensor as usb_devices_text_sensor
from esphome.const import CONF_NAME
from esphome.core import CORE

SLOT_DEFINE = "USB_DEVICES_SLOT_COUNT"


def _slot_counts() -> list[str]:
    return [str(d.value) for d in CORE.defines if d.name == SLOT_DEFINE]


def test_entities_are_registered(generate_main: Callable[[str], str]) -> None:
    main_cpp = generate_main("tests/component_tests/usb_devices/usb_devices.yaml")
    assert "usb_devices_1->set_count_sensor(" in main_cpp
    assert "usb_devices_1->set_host_channels_text_sensor(" in main_cpp
    assert main_cpp.count("usb_devices_1->register_device_text_sensor(") == 3
    assert _slot_counts() == ["3"]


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


@pytest.mark.parametrize(
    ("slots", "valid"),
    [(0, False), (1, True), (16, True), (17, False)],
)
def test_device_slot_limits(slots: int, valid: bool) -> None:
    devices = [{CONF_NAME: f"USB Device {i + 1}"} for i in range(slots)]
    schema = usb_devices_text_sensor.DEVICES_SCHEMA
    if valid:
        assert len(schema(devices)) == slots
    else:
        with pytest.raises(cv.Invalid):
            schema(devices)


def test_text_sensor_needs_an_entity() -> None:
    with pytest.raises(cv.Invalid, match="at least one"):
        usb_devices_text_sensor.CONFIG_SCHEMA({})

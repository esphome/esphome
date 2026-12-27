"""Tests for the usb_devices component."""

from collections.abc import Callable

import pytest

from esphome import config_validation as cv
from esphome.components.usb_devices import text_sensor as usb_devices_text_sensor
from esphome.const import CONF_DEVICES, CONF_NAME
from esphome.core import CORE

SLOT_DEFINE = "USB_DEVICES_SLOT_COUNT"


def _slot_counts() -> list[str]:
    return [str(d.value) for d in CORE.defines if d.name == SLOT_DEFINE]


def test_entities_are_registered(generate_main: Callable[[str], str]) -> None:
    main_cpp = generate_main("tests/component_tests/usb_devices/usb_devices.yaml")
    assert "usb_devices_1->set_count_sensor(" in main_cpp
    assert main_cpp.count("usb_devices_1->register_device_text_sensor(") == 3
    assert _slot_counts() == ["3"]


def test_hub_without_entities(generate_main: Callable[[str], str]) -> None:
    main_cpp = generate_main(
        "tests/component_tests/usb_devices/usb_devices_hub_only.yaml"
    )
    assert "App.register_component_(usb_devices_usbdevices_id" in main_cpp
    assert "register_device_text_sensor" not in main_cpp
    assert _slot_counts() == ["0"]


def _devices(slots: int) -> list[dict[str, str]]:
    return [{CONF_NAME: f"USB Device {i + 1}"} for i in range(slots)]


DEVICES_SCHEMA = usb_devices_text_sensor.CONFIG_SCHEMA.schema[CONF_DEVICES]


@pytest.mark.parametrize("slots", [1, 16])
def test_device_slot_limits_accepted(slots: int) -> None:
    assert len(DEVICES_SCHEMA(_devices(slots))) == slots


@pytest.mark.parametrize("slots", [0, 17])
def test_device_slot_limits_rejected(slots: int) -> None:
    with pytest.raises(cv.Invalid):
        DEVICES_SCHEMA(_devices(slots))

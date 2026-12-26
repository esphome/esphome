"""Tests for the code generation of usb_hid."""

from collections.abc import Callable
from pathlib import Path

import yaml

from esphome.components import usb_hid

ESPHOME_DIR = Path(usb_hid.__file__).parents[2]


def test_only_configured_automations_are_built(
    generate_main: Callable[[str], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/usb_hid/usb_hid.yaml")

    assert "add_on_key_press_automation(" in main_cpp
    assert "add_on_mouse_move_automation(" in main_cpp
    assert "add_on_key_release_automation(" not in main_cpp
    assert "add_on_mouse_wheel_automation(" not in main_cpp


def test_driver_version_matches_idf_component_yml() -> None:
    manifest = yaml.safe_load((ESPHOME_DIR / "idf_component.yml").read_text())
    version = manifest["dependencies"]["espressif/usb_host_hid"]["version"]

    assert version == usb_hid.USB_HOST_HID_VERSION

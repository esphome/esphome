"""Tests for the code generation of usb_gamepad."""

from collections.abc import Callable


def test_ids_and_only_configured_automations_are_generated(
    generate_main: Callable[[str], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/usb_gamepad/usb_gamepad.yaml")

    assert "USBGamepad(0x45E, 0x28E)" in main_cpp
    assert "add_on_button_press_automation(" in main_cpp
    assert "add_on_button_release_automation(" not in main_cpp
    assert "add_on_axis_automation(" not in main_cpp

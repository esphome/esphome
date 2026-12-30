"""Tests for the validation and code generation of usb_gamepad."""

from collections.abc import Callable

import pytest

from esphome.components.const import CONF_PID
from esphome.components.usb_gamepad import CONFIG_SCHEMA
from esphome.components.usb_host import CONF_VID
import esphome.config_validation as cv
from esphome.const import KEY_FRAMEWORK_VERSION, PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


def test_ids_and_only_configured_automations_are_generated(
    generate_main: Callable[[str], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/usb_gamepad/usb_gamepad.yaml")

    assert "USBGamepad(0x54C, 0x5C4)" in main_cpp
    assert "add_on_button_press_automation(" in main_cpp
    assert "add_on_button_release_automation(" not in main_cpp
    assert "add_on_axis_automation(" not in main_cpp


@pytest.mark.parametrize("version", [cv.Version(5, 5, 6), cv.Version(6, 0, 2)])
def test_refuses_an_older_esp_idf(
    set_core_config: SetCoreConfigCallable, version: cv.Version
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, core_data={KEY_FRAMEWORK_VERSION: version}
    )
    with pytest.raises(cv.Invalid, match="6.1.0"):
        CONFIG_SCHEMA({})


def test_defaults_take_any_controller(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        core_data={KEY_FRAMEWORK_VERSION: cv.Version(6, 1, 0)},
    )
    config = CONFIG_SCHEMA({})
    assert config[CONF_VID] == config[CONF_PID] == 0


@pytest.mark.parametrize(
    ("vid", "pid", "supported"),
    [
        (0x054C, 0x05C4, True),
        (0x054C, 0x09CC, True),
        (0x054C, 0, True),
        (0, 0x09CC, True),
        (0x045E, 0x02DD, False),
        (0x054C, 0x1234, False),
        (0x045E, 0, False),
        (0, 0x1234, False),
    ],
)
def test_only_ids_of_supported_controllers(
    set_core_config: SetCoreConfigCallable, vid: int, pid: int, supported: bool
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        core_data={KEY_FRAMEWORK_VERSION: cv.Version(6, 1, 0)},
    )
    ids = {CONF_VID: vid, CONF_PID: pid}
    if supported:
        assert CONFIG_SCHEMA(ids)[CONF_PID] == pid
    else:
        with pytest.raises(cv.Invalid, match="054C:05C4, 054C:09CC"):
            CONFIG_SCHEMA(ids)

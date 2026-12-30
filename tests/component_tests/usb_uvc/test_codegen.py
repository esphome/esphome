"""Tests for the usb_uvc code generation."""

from collections.abc import Callable

from esphome.components.esp32 import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE


def test_allows_the_worker_stack_in_psram(
    generate_main: Callable[[str], str],
) -> None:
    generate_main("tests/component_tests/usb_uvc/usb_uvc.yaml")
    assert (
        CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS][
            "CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM"
        ]
        is True
    )

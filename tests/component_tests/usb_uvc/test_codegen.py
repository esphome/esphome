"""Tests for the usb_uvc code generation."""

from collections.abc import Callable

from esphome.components.esp32 import KEY_ESP32, KEY_SDKCONFIG_OPTIONS, RawSdkconfigValue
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


def test_skips_the_end_of_header_check(
    generate_main: Callable[[str], str],
) -> None:
    generate_main("tests/component_tests/usb_uvc/usb_uvc.yaml")
    assert (
        CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS][
            "CONFIG_UVC_CHECK_PAYLOAD_HEADER_EOH"
        ]
        is False
    )


def test_keeps_an_explicit_end_of_header_check(
    generate_main: Callable[[str], str],
) -> None:
    generate_main("tests/component_tests/usb_uvc/usb_uvc_eoh_check.yaml")
    value = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS][
        "CONFIG_UVC_CHECK_PAYLOAD_HEADER_EOH"
    ]
    assert isinstance(value, RawSdkconfigValue)
    assert value.value == "y"


def test_auto_resolution_passes_zero_size(
    generate_main: Callable[[str], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/usb_uvc/usb_uvc_auto.yaml")
    assert "usb_uvc::UVCCamera(0x00, 0x00, 0, 0, 15, 2, 10000)" in main_cpp


def test_fixed_resolution_passes_its_size(
    generate_main: Callable[[str], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/usb_uvc/usb_uvc.yaml")
    assert "usb_uvc::UVCCamera(0x00, 0x00, 640, 480, 15, 2, 10000)" in main_cpp


def test_max_framerate_sets_the_frame_interval(
    generate_main: Callable[[str], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/usb_uvc/usb_uvc_max_framerate.yaml")
    assert "usb_uvc_uvccamera_id->set_min_frame_interval_ms(143);" in main_cpp


def test_max_framerate_at_framerate_leaves_the_frame_interval(
    generate_main: Callable[[str], str],
) -> None:
    main_cpp = generate_main(
        "tests/component_tests/usb_uvc/usb_uvc_max_framerate_at_framerate.yaml"
    )
    assert "set_min_frame_interval_ms" not in main_cpp


def test_no_max_framerate_leaves_the_frame_interval(
    generate_main: Callable[[str], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/usb_uvc/usb_uvc.yaml")
    assert "set_min_frame_interval_ms" not in main_cpp

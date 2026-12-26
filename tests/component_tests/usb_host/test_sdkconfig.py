"""Tests for the usb_host sdkconfig defaults."""

from collections.abc import Callable

import pytest

from esphome.components import usb_host
from esphome.components.esp32 import RawSdkconfigValue
from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE


def test_usb_host_uses_default_control_transfer_size(
    generate_main: Callable[[str], str],
) -> None:
    """usb_host retains its existing 1024-byte default."""
    generate_main("tests/component_tests/usb_host/usb_host.yaml")

    assert (
        CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS][
            "CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE"
        ]
        == 1024
    )


def test_usb_host_respects_explicit_control_transfer_size(
    generate_main: Callable[[str], str],
) -> None:
    """An explicit sdkconfig option takes precedence over the component default."""
    generate_main(
        "tests/component_tests/usb_host/usb_host_control_transfer_override.yaml"
    )

    value = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS][
        "CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE"
    ]
    assert isinstance(value, RawSdkconfigValue)
    assert value.value == "4096"


def test_usb_host_hubs_set_port_reset_recovery(
    generate_main: Callable[[str], str],
) -> None:
    """With hubs enabled, a hub port waits 100 ms after a reset."""
    generate_main("tests/component_tests/usb_host/usb_host_hubs.yaml")

    options = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert options["CONFIG_USB_HOST_HUBS_SUPPORTED"] is True
    assert options["CONFIG_USB_HOST_EXT_PORT_RESET_RECOVERY_DELAY_MS"] == 100


def test_usb_host_without_hubs_keeps_port_reset_recovery(
    generate_main: Callable[[str], str],
) -> None:
    """Without hubs the ESP-IDF default is left alone."""
    generate_main("tests/component_tests/usb_host/usb_host.yaml")

    assert (
        "CONFIG_USB_HOST_EXT_PORT_RESET_RECOVERY_DELAY_MS"
        not in CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    )


def test_usb_host_hubs_respect_explicit_port_reset_recovery(
    generate_main: Callable[[str], str],
) -> None:
    """An explicit sdkconfig option takes precedence over the hub default."""
    generate_main(
        "tests/component_tests/usb_host/usb_host_hubs_reset_recovery_override.yaml"
    )

    value = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS][
        "CONFIG_USB_HOST_EXT_PORT_RESET_RECOVERY_DELAY_MS"
    ]
    assert isinstance(value, RawSdkconfigValue)
    assert value.value == "250"


@pytest.mark.parametrize(
    ("requests", "expected"),
    [([], 1024), ([512], 1024), ([4096], 4096), ([2048, 4096, 3000], 4096)],
)
def test_control_transfer_size_takes_the_largest_request(
    requests: list[int], expected: int
) -> None:
    """A client can ask for a larger buffer, never for one below the default."""
    for size in requests:
        usb_host.request_control_transfer_size(size)
    assert usb_host.control_transfer_size() == expected


def test_control_transfer_size_request_reaches_sdkconfig(
    generate_main: Callable[[str], str],
) -> None:
    """The size a client asked for is the one written to the sdkconfig."""
    usb_host.request_control_transfer_size(4096)
    generate_main("tests/component_tests/usb_host/usb_host.yaml")

    assert (
        CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS][
            "CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE"
        ]
        == 4096
    )


@pytest.mark.parametrize(
    ("requests", "warned"),
    [([], False), ([2048], False), ([4096], False), ([8192], True)],
)
def test_user_control_transfer_size_below_a_request_warns(
    requests: list[int],
    warned: bool,
    generate_main: Callable[[str], str],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The user's 4096 is kept; a warning says when a client asked for more."""
    for size in requests:
        usb_host.request_control_transfer_size(size)
    generate_main(
        "tests/component_tests/usb_host/usb_host_control_transfer_override.yaml"
    )

    value = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS][
        "CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE"
    ]
    assert value.value == "4096"
    assert ("a component asks for 8192" in caplog.text) is warned

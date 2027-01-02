"""Tests for the usb_host max_transfer_requests limit with usb_uart."""

import pytest

from esphome import config_validation as cv
from esphome.components import usb_host
from esphome.components.esp32 import VARIANT_ESP32S3
from esphome.const import (
    CONF_CHANNELS,
    CONF_FRAMEWORK,
    CONF_ID,
    KEY_IDF_VERSION,
    KEY_VARIANT,
    PlatformFramework,
)
from tests.component_tests.types import SetCoreConfigCallable
from tests.component_tests.usb_host import IDF_5_5


def _set_config(set_core_config: SetCoreConfigCallable, uarts: list) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_VARIANT: VARIANT_ESP32S3, KEY_IDF_VERSION: IDF_5_5},
        full_config={
            "esp32": {CONF_FRAMEWORK: {"sdkconfig_options": {}}},
            "usb_uart": uarts,
        },
    )


def _uart(channels: int) -> dict:
    return {
        CONF_ID: f"uart_{channels}",
        usb_host.CONF_VID: channels,
        CONF_CHANNELS: [{}] * channels,
    }


@pytest.mark.parametrize(
    ("uarts", "requests"),
    [([_uart(1)], 1), ([_uart(2)], 2), ([_uart(1), _uart(2)], 2)],
)
def test_usb_uart_needs_a_slot_more_than_its_channels(
    set_core_config: SetCoreConfigCallable, uarts: list, requests: int
) -> None:
    _set_config(set_core_config, uarts)
    with pytest.raises(cv.Invalid, match="one more than its channels"):
        usb_host.FINAL_VALIDATE_SCHEMA({usb_host.CONF_MAX_TRANSFER_REQUESTS: requests})


@pytest.mark.parametrize(
    ("uarts", "requests"),
    [([_uart(1)], 2), ([_uart(2)], 3), ([_uart(1), _uart(2)], 3), ([], 1)],
)
def test_transfer_slots_accepted(
    set_core_config: SetCoreConfigCallable, uarts: list, requests: int
) -> None:
    _set_config(set_core_config, uarts)
    usb_host.FINAL_VALIDATE_SCHEMA({usb_host.CONF_MAX_TRANSFER_REQUESTS: requests})

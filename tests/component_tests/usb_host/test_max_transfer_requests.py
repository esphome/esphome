"""Tests for the usb_host max_transfer_requests limit with usb_uart."""

import pytest

from esphome import config_validation as cv
from esphome.components import usb_host
from esphome.components.esp32 import VARIANT_ESP32S3
from esphome.const import (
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


def test_usb_uart_refuses_one_transfer_slot(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_config(set_core_config, [{CONF_ID: "uart_0"}])
    with pytest.raises(cv.Invalid, match="at least 2"):
        usb_host.FINAL_VALIDATE_SCHEMA({usb_host.CONF_MAX_TRANSFER_REQUESTS: 1})


@pytest.mark.parametrize(
    ("uarts", "requests"),
    [([{CONF_ID: "uart_0"}], 2), ([], 1)],
)
def test_transfer_slots_accepted(
    set_core_config: SetCoreConfigCallable, uarts: list, requests: int
) -> None:
    _set_config(set_core_config, uarts)
    usb_host.FINAL_VALIDATE_SCHEMA({usb_host.CONF_MAX_TRANSFER_REQUESTS: requests})

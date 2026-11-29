"""Tests for rejecting BLE 4.2 and 5.0 features together when connections are made."""

from collections.abc import Callable
from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components import esp32_ble
from esphome.components.esp32 import CONF_SDKCONFIG_OPTIONS
from esphome.const import CONF_FRAMEWORK


@pytest.mark.parametrize(
    ("options", "connects", "valid"),
    [
        ({}, True, True),
        ({"CONFIG_BT_BLE_50_FEATURES_SUPPORTED": "y"}, True, False),
        (
            {
                "CONFIG_BT_BLE_50_FEATURES_SUPPORTED": "y",
                "CONFIG_BT_BLE_42_FEATURES_SUPPORTED": "y",
            },
            True,
            False,
        ),
        (
            {
                "CONFIG_BT_BLE_50_FEATURES_SUPPORTED": "y",
                "CONFIG_BT_BLE_42_FEATURES_SUPPORTED": "n",
            },
            True,
            True,
        ),
        ({"CONFIG_BT_BLE_50_FEATURES_SUPPORTED": "n"}, True, True),
        ({"CONFIG_BT_BLE_50_FEATURES_SUPPORTED": "y"}, False, True),
    ],
)
def test_ble_42_and_50_rejected_when_connecting(
    set_component_config: Callable[[str, Any], None],
    options: dict[str, str],
    connects: bool,
    valid: bool,
) -> None:
    set_component_config("esp32", {CONF_FRAMEWORK: {CONF_SDKCONFIG_OPTIONS: options}})
    if connects:
        esp32_ble.consume_connection_slots(3, "bluetooth_proxy")({})
        esp32_ble.consume_connection_slots(1, "ble_client")({})
    if valid:
        esp32_ble.validate_ble_feature_sets()
    else:
        with pytest.raises(
            cv.Invalid, match=r"connections are made \(by ble_client, bluetooth_proxy\)"
        ):
            esp32_ble.validate_ble_feature_sets()

"""Tests for rejecting BLE feature sets that break connections or the build."""

from collections.abc import Callable
from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components import esp32_ble
from esphome.components.esp32 import CONF_SDKCONFIG_OPTIONS
from esphome.const import CONF_FRAMEWORK
from esphome.core import CORE

NO_ADVERTISING = {esp32_ble.CONF_ADVERTISING: False}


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
            False,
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
        esp32_ble.validate_ble_feature_sets(NO_ADVERTISING)
    else:
        with pytest.raises(
            cv.Invalid, match=r"connections are made \(by ble_client, bluetooth_proxy\)"
        ):
            esp32_ble.validate_ble_feature_sets(NO_ADVERTISING)


@pytest.mark.parametrize(
    ("integrations", "advertising", "users"),
    [
        ({"esp32_ble_tracker"}, False, "esp32_ble_tracker"),
        (
            {"esp32_ble_tracker", "bluetooth_proxy"},
            False,
            "bluetooth_proxy, esp32_ble_tracker",
        ),
        ({"esp32_ble_tracker", "ble_client"}, False, "ble_client, esp32_ble_tracker"),
        ({"esp32_ble_beacon"}, False, "esp32_ble_beacon"),
        ({"esp32_ble_server"}, False, "esp32_ble_server"),
        (set(), True, "esp32_ble advertising"),
        (set(), False, None),
    ],
)
def test_ble_42_off_rejected_for_legacy_api_users(
    set_component_config: Callable[[str, Any], None],
    integrations: set[str],
    advertising: bool,
    users: str | None,
) -> None:
    set_component_config(
        "esp32",
        {
            CONF_FRAMEWORK: {
                CONF_SDKCONFIG_OPTIONS: {
                    "CONFIG_BT_BLE_42_FEATURES_SUPPORTED": "n",
                    "CONFIG_BT_BLE_50_FEATURES_SUPPORTED": "y",
                }
            }
        },
    )
    CORE.loaded_integrations.update(integrations)
    config = {esp32_ble.CONF_ADVERTISING: advertising}
    if users is None:
        esp32_ble.validate_ble_feature_sets(config)
    else:
        with pytest.raises(cv.Invalid, match=rf"^{users} need BLE 4\.2 features"):
            esp32_ble.validate_ble_feature_sets(config)

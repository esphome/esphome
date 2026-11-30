"""Tests for rejecting BLE feature sets that break connections or the build."""

from collections.abc import Callable
from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components import ble_client, bluetooth_proxy, esp32_ble
from esphome.components.bluetooth_proxy import CONF_CONNECTIONS
from esphome.components.esp32 import CONF_SDKCONFIG_OPTIONS
from esphome.components.esp32.const import (
    KEY_ESP32,
    KEY_VARIANT,
    VARIANT_ESP32,
    VARIANT_ESP32C3,
)
from esphome.const import CONF_ACTIVE, CONF_FRAMEWORK, CONF_MAC_ADDRESS
from esphome.core import CORE

NO_ADVERTISING = {esp32_ble.CONF_ADVERTISING: False}


@pytest.fixture(autouse=True)
def variant() -> None:
    """Run on a chip whose controller supports BLE 5.0."""
    CORE.data.setdefault(KEY_ESP32, {})[KEY_VARIANT] = VARIANT_ESP32C3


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
    ("integrations", "advertising", "message"),
    [
        ({"esp32_ble_tracker"}, False, "esp32_ble_tracker needs"),
        (
            {"esp32_ble_tracker", "bluetooth_proxy"},
            False,
            "bluetooth_proxy, esp32_ble_tracker need BLE 4\\.2 features: they use",
        ),
        (
            {"esp32_ble_tracker", "ble_client"},
            False,
            "ble_client, esp32_ble_tracker need",
        ),
        (
            {"esp32_ble_beacon"},
            False,
            "esp32_ble_beacon needs BLE 4\\.2 features: it uses",
        ),
        ({"esp32_ble_server"}, False, "esp32_ble_server needs"),
        (set(), True, "esp32_ble advertising needs"),
        (set(), False, None),
    ],
)
def test_ble_42_off_rejected_for_legacy_api_users(
    set_component_config: Callable[[str, Any], None],
    integrations: set[str],
    advertising: bool,
    message: str | None,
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
    if message is None:
        esp32_ble.validate_ble_feature_sets(config)
    else:
        with pytest.raises(cv.Invalid, match=rf"^{message}"):
            esp32_ble.validate_ble_feature_sets(config)


def _run_schema(consumer: str) -> None:
    """Validate a real consumer config, which reserves its connection slots."""
    if consumer == "bluetooth_proxy":
        bluetooth_proxy._esp32_config_schema()({CONF_ACTIVE: True})
    elif consumer == "bluetooth_proxy connections":
        bluetooth_proxy._esp32_config_schema()(
            {CONF_ACTIVE: True, CONF_CONNECTIONS: [{}, {}]}
        )
    else:
        ble_client.CONFIG_SCHEMA({CONF_MAC_ADDRESS: "AA:BB:CC:DD:EE:FF"})


@pytest.mark.parametrize(
    ("consumer", "name"),
    [
        ("bluetooth_proxy", "bluetooth_proxy"),
        ("bluetooth_proxy connections", "bluetooth_proxy"),
        ("ble_client", "ble_client"),
    ],
)
@pytest.mark.parametrize(
    ("options", "match"),
    [
        (
            {"CONFIG_BT_BLE_50_FEATURES_SUPPORTED": "y"},
            r"connections are made \(by {name}\)",
        ),
        (
            {
                "CONFIG_BT_BLE_42_FEATURES_SUPPORTED": "n",
                "CONFIG_BT_BLE_50_FEATURES_SUPPORTED": "y",
            },
            r"^{name}, esp32_ble_tracker need BLE 4\.2 features",
        ),
    ],
)
def test_real_consumer_schemas_trigger_the_checks(
    set_component_config: Callable[[str, Any], None],
    consumer: str,
    name: str,
    options: dict[str, str],
    match: str,
) -> None:
    set_component_config("esp32", {CONF_FRAMEWORK: {CONF_SDKCONFIG_OPTIONS: options}})
    CORE.loaded_integrations.update({name, "esp32_ble_tracker"})
    _run_schema(consumer)
    with pytest.raises(cv.Invalid, match=match.format(name=name)):
        esp32_ble.validate_ble_feature_sets(NO_ADVERTISING)


def test_explicit_proxy_connections_reserve_their_slots() -> None:
    _run_schema("bluetooth_proxy connections")
    assert CORE.data[esp32_ble.DOMAIN][esp32_ble.KEY_USED_CONNECTION_SLOTS] == [
        "bluetooth_proxy",
        "bluetooth_proxy",
    ]


def test_ble_50_ignored_on_original_esp32(
    set_component_config: Callable[[str, Any], None],
) -> None:
    """ESP-IDF ignores BLE 5.0 on the original ESP32, so 4.2 alone is in effect there."""
    CORE.data[KEY_ESP32][KEY_VARIANT] = VARIANT_ESP32
    set_component_config(
        "esp32",
        {
            CONF_FRAMEWORK: {
                CONF_SDKCONFIG_OPTIONS: {"CONFIG_BT_BLE_50_FEATURES_SUPPORTED": "y"}
            }
        },
    )
    esp32_ble.consume_connection_slots(3, "bluetooth_proxy")({})
    esp32_ble.validate_ble_feature_sets(NO_ADVERTISING)

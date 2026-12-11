"""Tests for rejecting BLE feature sets that break connections or the build."""

from collections.abc import Callable
from pathlib import Path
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
from esphome.components.esp32_hosted import DOMAIN as ESP32_HOSTED_DOMAIN
from esphome.config import read_config
from esphome.const import (
    CONF_ACTIVE,
    CONF_FRAMEWORK,
    CONF_MAC_ADDRESS,
    KEY_CORE,
    KEY_TARGET_PLATFORM,
    PLATFORM_ESP32,
)
from esphome.core import CORE

NO_ADVERTISING = {esp32_ble.CONF_ADVERTISING: False}


@pytest.fixture(autouse=True)
def variant() -> None:
    """Run on a chip whose controller supports BLE 5.0."""
    CORE.data.setdefault(KEY_CORE, {})[KEY_TARGET_PLATFORM] = PLATFORM_ESP32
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


def test_ble_42_value_other_than_n_keeps_it_on(
    set_component_config: Callable[[str, Any], None],
) -> None:
    """A value other than y or n leaves BLE 4.2 at its default, on."""
    set_component_config(
        "esp32",
        {
            CONF_FRAMEWORK: {
                CONF_SDKCONFIG_OPTIONS: {"CONFIG_BT_BLE_42_FEATURES_SUPPORTED": "true"}
            }
        },
    )
    CORE.loaded_integrations.add("esp32_ble_tracker")
    esp32_ble.validate_ble_feature_sets({esp32_ble.CONF_ADVERTISING: True})


@pytest.mark.parametrize(
    ("variant", "options", "integrations", "advertising", "message"),
    [
        (
            VARIANT_ESP32C3,
            {"CONFIG_BT_BLE_42_FEATURES_SUPPORTED": "n"},
            {"esp32_ble_tracker", "bluetooth_proxy"},
            False,
            "bluetooth_proxy, esp32_ble_tracker need",
        ),
        (
            VARIANT_ESP32,
            {
                "CONFIG_BT_BLE_42_FEATURES_SUPPORTED": "n",
                "CONFIG_BT_BLE_50_FEATURES_SUPPORTED": "y",
            },
            {"esp32_ble_tracker", "bluetooth_proxy"},
            True,
            "bluetooth_proxy, esp32_ble advertising, esp32_ble_tracker need",
        ),
        (
            VARIANT_ESP32C3,
            {"CONFIG_BT_BLE_42_FEATURES_SUPPORTED": "n"},
            {"esp32_ble_beacon"},
            False,
            "esp32_ble_beacon needs",
        ),
    ],
)
def test_ble_42_off_rejected_without_ble_50(
    set_component_config: Callable[[str, Any], None],
    variant: str,
    options: dict[str, str],
    integrations: set[str],
    advertising: bool,
    message: str,
) -> None:
    """With BLE 4.2 off, ESP-IDF leaves out the legacy scan and advertising calls even with BLE 5.0 off."""
    CORE.data.setdefault(KEY_ESP32, {})[KEY_VARIANT] = variant
    set_component_config("esp32", {CONF_FRAMEWORK: {CONF_SDKCONFIG_OPTIONS: options}})
    CORE.loaded_integrations.update(integrations)
    with pytest.raises(cv.Invalid, match=rf"^{message}"):
        esp32_ble.validate_ble_feature_sets({esp32_ble.CONF_ADVERTISING: advertising})


@pytest.mark.parametrize(
    ("ble_50", "connects", "clause"),
    [("y", True, True), ("y", False, False), ("n", True, False)],
)
def test_ble_42_off_message_mentions_ble_50(
    set_component_config: Callable[[str, Any], None],
    ble_50: str,
    connects: bool,
    clause: bool,
) -> None:
    """The 4.2-off error also asks to drop 5.0 only when 5.0 is on and connections are made."""
    set_component_config(
        "esp32",
        {
            CONF_FRAMEWORK: {
                CONF_SDKCONFIG_OPTIONS: {
                    "CONFIG_BT_BLE_42_FEATURES_SUPPORTED": "n",
                    "CONFIG_BT_BLE_50_FEATURES_SUPPORTED": ble_50,
                }
            }
        },
    )
    CORE.loaded_integrations.update({"esp32_ble_tracker", "bluetooth_proxy"})
    if connects:
        esp32_ble.consume_connection_slots(1, "bluetooth_proxy")({})
    with pytest.raises(cv.Invalid) as err:
        esp32_ble.validate_ble_feature_sets({esp32_ble.CONF_ADVERTISING: False})
    assert (
        "Also remove CONFIG_BT_BLE_50_FEATURES_SUPPORTED" in str(err.value)
    ) is clause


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
def test_real_consumer_schemas_trigger_the_checks(
    set_component_config: Callable[[str, Any], None],
    consumer: str,
    name: str,
) -> None:
    set_component_config(
        "esp32",
        {
            CONF_FRAMEWORK: {
                CONF_SDKCONFIG_OPTIONS: {"CONFIG_BT_BLE_50_FEATURES_SUPPORTED": "y"}
            }
        },
    )
    _run_schema(consumer)
    with pytest.raises(cv.Invalid, match=rf"connections are made \(by {name}\)"):
        esp32_ble.validate_ble_feature_sets(NO_ADVERTISING)


def test_explicit_proxy_connections_reserve_their_slots() -> None:
    _run_schema("bluetooth_proxy connections")
    assert CORE.data[esp32_ble.DOMAIN][esp32_ble.KEY_USED_CONNECTION_SLOTS] == [
        "bluetooth_proxy",
        "bluetooth_proxy",
    ]


@pytest.mark.parametrize("hosted", [False, True])
def test_ble_50_on_original_esp32(
    set_component_config: Callable[[str, Any], None],
    hosted: bool,
) -> None:
    """The original ESP32's own controller has no BLE 5.0, so ESP-IDF ignores the option;
    a hosted controller can have it, so the check applies there."""
    CORE.data[KEY_ESP32][KEY_VARIANT] = VARIANT_ESP32
    set_component_config(
        "esp32",
        {
            CONF_FRAMEWORK: {
                CONF_SDKCONFIG_OPTIONS: {"CONFIG_BT_BLE_50_FEATURES_SUPPORTED": "y"}
            }
        },
    )
    if hosted:
        set_component_config(ESP32_HOSTED_DOMAIN, {})
    esp32_ble.consume_connection_slots(3, "bluetooth_proxy")({})
    if hosted:
        with pytest.raises(
            cv.Invalid, match=r"connections are made \(by bluetooth_proxy\)"
        ):
            esp32_ble.validate_ble_feature_sets(NO_ADVERTISING)
    else:
        esp32_ble.validate_ble_feature_sets(NO_ADVERTISING)


def test_full_config_active_proxy_rejected(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
) -> None:
    """An active proxy, with esp32_ble loaded automatically, fails real config validation."""
    CORE.config_path = component_config_path("active_proxy_ble50.yaml")
    assert read_config({}) is None
    assert "connections are made (by bluetooth_proxy)" in capsys.readouterr().out


def test_full_config_passive_proxy_accepted(
    component_config_path: Callable[[str], Path],
) -> None:
    CORE.config_path = component_config_path("passive_proxy_ble50.yaml")
    assert read_config({}) is not None

"""Tests for the genibus_ble final validation: one bus per BLE client."""

import pytest

from esphome import config_validation as cv
from esphome.components import genibus_ble
from esphome.components.ble_client import CONF_BLE_CLIENT_ID
from esphome.const import CONF_PLATFORM, PlatformFramework
from esphome.core import ID
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


def _entry(client_id: str) -> ConfigType:
    return {CONF_BLE_CLIENT_ID: ID(client_id)}


def _alpha3(client_id: str) -> ConfigType:
    return {CONF_PLATFORM: "alpha3", CONF_BLE_CLIENT_ID: ID(client_id)}


@pytest.mark.parametrize(
    ("entries", "sensors"),
    [
        ([_entry("pump_a"), _entry("pump_b")], []),
        ([_entry("pump_a")], [_alpha3("pump_b")]),
    ],
    ids=["buses_on_distinct_clients", "alpha3_on_another_client"],
)
def test_accepts(
    set_core_config: SetCoreConfigCallable,
    entries: list[ConfigType],
    sensors: list[ConfigType],
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={genibus_ble.DOMAIN: entries, "sensor": sensors},
    )
    for entry in entries:
        genibus_ble._final_validate(entry)


@pytest.mark.parametrize(
    ("entries", "sensors"),
    [
        ([_entry("pump"), _entry("pump")], []),
        ([_entry("pump")], [_alpha3("pump")]),
    ],
    ids=["two_buses_on_one_client", "alpha3_on_the_same_client"],
)
def test_rejects(
    set_core_config: SetCoreConfigCallable,
    entries: list[ConfigType],
    sensors: list[ConfigType],
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={genibus_ble.DOMAIN: entries, "sensor": sensors},
    )
    with pytest.raises(cv.Invalid, match="used by more than one genibus_ble or alpha3"):
        genibus_ble._final_validate(entries[0])

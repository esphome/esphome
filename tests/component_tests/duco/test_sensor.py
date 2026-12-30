"""Tests for the duco sensor configuration schema."""

import pytest

from esphome import config_validation as cv
from esphome.components.duco.sensor import (
    CONF_FLOW_LEVEL,
    CONF_FLOW_LEVEL_REQUEST,
    CONF_TIME_REMAINING,
    SENSORS,
)
from esphome.const import CONF_ADDRESS, CONF_CO2, CONF_NAME, PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


@pytest.fixture(autouse=True)
def esp32(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)


@pytest.mark.parametrize(
    ("key", "config", "address"),
    [
        (CONF_FLOW_LEVEL, {CONF_NAME: "Flow"}, 1),
        (CONF_FLOW_LEVEL, {CONF_NAME: "Flow", CONF_ADDRESS: 68}, 68),
        (CONF_FLOW_LEVEL_REQUEST, {CONF_NAME: "Request", CONF_ADDRESS: 1}, 1),
        (CONF_TIME_REMAINING, {CONF_NAME: "Time"}, 1),
        (CONF_CO2, {CONF_NAME: "CO2", CONF_ADDRESS: 0}, 0),
    ],
)
def test_node_address_accepted(key: str, config: dict, address: int) -> None:
    assert SENSORS[key][2](config)[0][CONF_ADDRESS] == address


@pytest.mark.parametrize(
    ("key", "config"),
    [
        (CONF_FLOW_LEVEL, {CONF_NAME: "Flow", CONF_ADDRESS: 0}),
        (CONF_FLOW_LEVEL, {CONF_NAME: "Flow", CONF_ADDRESS: 69}),
        (CONF_FLOW_LEVEL_REQUEST, {CONF_NAME: "Request", CONF_ADDRESS: 0}),
        (CONF_FLOW_LEVEL_REQUEST, {CONF_NAME: "Request"}),
        (CONF_TIME_REMAINING, {CONF_NAME: "Time", CONF_ADDRESS: 0}),
    ],
)
def test_node_address_rejected(key: str, config: dict) -> None:
    with pytest.raises(cv.Invalid):
        SENSORS[key][2](config)

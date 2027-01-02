"""Tests for the ccs811 update_interval validation."""

import pytest

from esphome import config_validation as cv
from esphome.components.ccs811.sensor import CONFIG_SCHEMA
from esphome.const import CONF_UPDATE_INTERVAL


@pytest.mark.parametrize("interval", ["1s", "10s", "60s", "5min"])
def test_interval_of_one_second_or_more_is_accepted(interval: str) -> None:
    config = CONFIG_SCHEMA({CONF_UPDATE_INTERVAL: interval})
    assert config[CONF_UPDATE_INTERVAL] == cv.poll_update_interval(interval)


def test_default_interval_is_60s() -> None:
    assert CONFIG_SCHEMA({})[CONF_UPDATE_INTERVAL] == cv.poll_update_interval("60s")


@pytest.mark.parametrize("interval", ["250ms", "500ms", "999ms"])
def test_sub_second_interval_is_rejected(interval: str) -> None:
    # Below 1 s the sensor only updates RAW_DATA, so eCO2 and TVOC would never change
    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA({CONF_UPDATE_INTERVAL: interval})


def test_never_is_accepted() -> None:
    config = CONFIG_SCHEMA({CONF_UPDATE_INTERVAL: "never"})
    assert config[CONF_UPDATE_INTERVAL] == cv.poll_update_interval("never")


def test_interval_above_the_polling_limit_is_rejected() -> None:
    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA({CONF_UPDATE_INTERVAL: "30d"})

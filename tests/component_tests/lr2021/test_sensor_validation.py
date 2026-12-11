"""Tests for the lr2021 noise floor sensor's final validation."""

from typing import Any

import pytest

from esphome.components.lr2021 import sensor as lr2021_sensor
from esphome.config import Config
import esphome.config_validation as cv
from esphome.const import CONF_ID, PlatformFramework
from esphome.core import ID
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable

RADIO_ID = "radio"


def _radio(**options: Any) -> ConfigType:
    return {
        CONF_ID: ID(RADIO_ID, is_declaration=True, type="lr2021"),
        "modulation": "FSK",
        "preamble_detect": 2,
        "sync_value": [0x2D, 0xD4],
        **options,
    }


@pytest.mark.parametrize(
    ("radio", "message"),
    [
        (_radio(), None),
        (_radio(modulation="LORA", sync_value=[], preamble_detect=0), None),
        (_radio(sync_value=[]), "needs a 'sync_value'"),
        (_radio(preamble_detect=0), "needs a nonzero 'preamble_detect'"),
    ],
)
def test_sensor_final_validate(
    set_core_config: SetCoreConfigCallable,
    radio: ConfigType,
    message: str | None,
) -> None:
    full = Config()
    full["lr2021"] = radio
    full.declare_ids.append((radio[CONF_ID], ["lr2021", CONF_ID]))
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full)
    config = {"lr2021_id": ID(RADIO_ID, is_declaration=False, type="lr2021")}
    if message is None:
        assert lr2021_sensor.FINAL_VALIDATE_SCHEMA(config) is config
        return
    with pytest.raises(cv.Invalid, match=message):
        lr2021_sensor.FINAL_VALIDATE_SCHEMA(config)

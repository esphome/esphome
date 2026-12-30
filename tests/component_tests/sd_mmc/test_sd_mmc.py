"""Tests for the final validation of the sd_mmc storage platform."""

import pytest

from esphome import config_validation as cv
from esphome.components.sd_mmc.storage import FINAL_VALIDATE_SCHEMA
from esphome.const import PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable

CARD = {"platform": "sd_mmc"}


@pytest.mark.parametrize(
    ("full_config", "message"),
    [
        ({"storage": [CARD]}, None),
        (
            {"storage": [CARD], "esp32_hosted": {"type": "sdio", "slot": 1}},
            None,
        ),
        ({"storage": [CARD], "esp32_hosted": {"type": "spi"}}, None),
        (
            {"storage": [CARD], "esp32_hosted": {"type": "sdio", "slot": 0}},
            "esp32_hosted uses SDMMC slot 0",
        ),
        ({"storage": [CARD, CARD]}, "Only one SD card"),
    ],
)
def test_slot_conflicts(
    set_core_config: SetCoreConfigCallable,
    full_config: dict[str, object],
    message: str | None,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full_config)
    if message is None:
        FINAL_VALIDATE_SCHEMA(CARD)
        return
    with pytest.raises(cv.Invalid, match=message):
        FINAL_VALIDATE_SCHEMA(CARD)

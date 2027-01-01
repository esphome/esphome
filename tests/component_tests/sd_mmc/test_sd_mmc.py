"""Tests for the validation of the sd_mmc storage platform."""

import pytest

from esphome import config_validation as cv
from esphome.components.esp32 import KEY_BOARD, KEY_VARIANT, VARIANT_ESP32P4
from esphome.components.sd_mmc.storage import CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA
from esphome.const import PlatformFramework
from esphome.pins import PIN_SCHEMA_REGISTRY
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


@pytest.mark.parametrize(
    ("bus_width", "expected"),
    [(1, {39, 43, 44}), (4, {39, 40, 41, 42, 43, 44})],
)
def test_claims_the_pins_of_the_slot(
    set_core_config: SetCoreConfigCallable, bus_width: int, expected: set[int]
) -> None:
    """Another use of these pins is reported, and the free data lines can be used."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={
            KEY_BOARD: "esp32-p4-evboard",
            KEY_VARIANT: VARIANT_ESP32P4,
        },
    )
    PIN_SCHEMA_REGISTRY.reset()
    CONFIG_SCHEMA({"id": "sd_card", "bus_width": bus_width})
    assert {number for _, _, number in PIN_SCHEMA_REGISTRY.pins_used} == expected

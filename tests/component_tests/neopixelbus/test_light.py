"""Tests for the neopixelbus light platform validation."""

import pytest

from esphome import config_validation as cv
from esphome.components.neopixelbus.light import CONFIG_SCHEMA
from esphome.const import PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    "platform_framework",
    [
        PlatformFramework.RP2_ARDUINO,
        PlatformFramework.BK72XX_ARDUINO,
        PlatformFramework.RTL87XX_ARDUINO,
        PlatformFramework.LN882X_ARDUINO,
        PlatformFramework.HOST_NATIVE,
        PlatformFramework.NRF52_ZEPHYR,
    ],
)
def test_rejected_outside_esp8266(
    set_core_config: SetCoreConfigCallable,
    platform_framework: PlatformFramework,
) -> None:
    """Neopixelbus is only built for ESP8266."""
    set_core_config(platform_framework)
    with pytest.raises(cv.Invalid, match="only available on"):
        CONFIG_SCHEMA({})

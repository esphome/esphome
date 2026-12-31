"""Shared helpers for the usb_host component tests."""

from esphome import config_validation as cv
from esphome.const import (
    CONF_FRAMEWORK,
    KEY_IDF_VERSION,
    KEY_VARIANT,
    PlatformFramework,
)
from tests.component_tests.types import SetCoreConfigCallable

IDF_5_5 = cv.Version(5, 5, 6)


def set_variant(
    set_core_config: SetCoreConfigCallable, variant: str, idf: cv.Version = IDF_5_5
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_VARIANT: variant, KEY_IDF_VERSION: idf},
        full_config={"esp32": {CONF_FRAMEWORK: {"sdkconfig_options": {}}}},
    )

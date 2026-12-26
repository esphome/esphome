"""Tests for the validation and code generation of usb_storage."""

from collections.abc import Callable

import pytest

from esphome import config_validation as cv
from esphome.components.const import CONF_PID
from esphome.components.esp32 import VARIANT_ESP32P4
from esphome.components.usb_host import CONF_VID
from esphome.components.usb_storage.storage import CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA
from esphome.config import Config
from esphome.const import (
    CONF_ID,
    CONF_PLATFORM,
    KEY_FRAMEWORK_VERSION,
    KEY_VARIANT,
    PlatformFramework,
)
from esphome.core import ID
import esphome.final_validate as fv
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


def _entry(name: str, **filters: int | str) -> ConfigType:
    return {
        CONF_PLATFORM: "usb_storage",
        CONF_ID: ID(name),
        CONF_VID: 0,
        CONF_PID: 0,
        **filters,
    }


def test_filters_are_passed_to_the_client(generate_main: Callable[[str], str]) -> None:
    main_cpp = generate_main("tests/component_tests/usb_storage/usb_storage.yaml")

    assert "usb_storage::USBStorage(0x4321, 0x00)" in main_cpp
    assert "usb_storage::USBStorage(0x1234, 0x5678)" in main_cpp
    assert 'my_stick->set_product_filter(u"Card Reader")' in main_cpp
    assert "any_stick->set_product_filter(" not in main_cpp


@pytest.mark.parametrize(
    ("entries", "valid"),
    [
        ([_entry("a")], True),
        ([_entry("a", vid=1), _entry("b", vid=2)], True),
        ([_entry("a", product="One"), _entry("b", product="Two")], True),
        ([_entry("a"), _entry("b")], False),
        ([_entry("a"), _entry("b", vid=1, pid=2)], False),
        ([_entry("a", vid=1), _entry("b", vid=1, product="Two")], False),
    ],
)
def test_entries_must_not_match_the_same_device(
    entries: list[ConfigType], valid: bool
) -> None:
    full_config = Config()
    full_config["storage"] = entries
    token = fv.full_config.set(full_config)
    try:
        if valid:
            FINAL_VALIDATE_SCHEMA(entries[0])
            return
        with pytest.raises(cv.Invalid, match="USB configs overlap: a, b"):
            FINAL_VALIDATE_SCHEMA(entries[0])
    finally:
        fv.full_config.reset(token)


def test_needs_esp_idf_6(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={
            KEY_VARIANT: VARIANT_ESP32P4,
            KEY_FRAMEWORK_VERSION: cv.Version(5, 5, 6),
        },
    )
    with pytest.raises(cv.Invalid, match="6.0.0"):
        CONFIG_SCHEMA({CONF_ID: "stick"})

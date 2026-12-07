"""Tests for esp32.partition_table_labels()."""

from collections.abc import Callable

import pytest

from esphome.components.esp32 import (
    KEY_CUSTOM_PARTITIONS,
    KEY_PARTITION_TABLE_FILE,
    add_partition,
    partition_table_labels,
)
from esphome.const import PlatformFramework


@pytest.mark.parametrize(
    ("platform_framework", "framework_labels"),
    [
        (PlatformFramework.ESP32_IDF, {"nvs"}),
        (PlatformFramework.ESP32_ARDUINO, {"eeprom", "spiffs", "nvs"}),
    ],
)
def test_generated_table_labels(
    set_core_config: Callable[..., None],
    platform_framework: PlatformFramework,
    framework_labels: set[str],
) -> None:
    set_core_config(platform_framework, platform_data={KEY_CUSTOM_PARTITIONS: {}})
    add_partition("fsdata", "data", "undefined", 0x4000)
    assert (
        partition_table_labels()
        == {
            "otadata",
            "phy_init",
            "app0",
            "app1",
            "fsdata",
        }
        | framework_labels
    )


def test_partition_table_file_gives_none(
    set_core_config: Callable[..., None],
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_PARTITION_TABLE_FILE: True}
    )
    assert partition_table_labels() is None

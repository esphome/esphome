"""Tests for esp32.partition_table_labels()."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32 import (
    KEY_CUSTOM_PARTITIONS,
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


@pytest.mark.parametrize(
    ("config_file", "expected"),
    [
        (
            "partition_labels_list.yaml",
            {"otadata", "phy_init", "app0", "app1", "nvs", "fsdata"},
        ),
        ("partition_labels_csv.yaml", None),
        ("partition_labels_pio_option_platformio.yaml", None),
        (
            "partition_labels_pio_option_esp_idf.yaml",
            {"otadata", "phy_init", "app0", "app1", "nvs"},
        ),
    ],
)
def test_labels_after_codegen(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    expected: set[str] | None,
) -> None:
    generate_main(component_config_path(config_file))
    assert partition_table_labels() == expected

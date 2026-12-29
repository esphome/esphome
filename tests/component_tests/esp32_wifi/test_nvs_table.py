"""Tests for the Wi-Fi driver settings table that is read from flash."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32 import (
    ESP_IDF_FRAMEWORK_VERSION_LOOKUP,
    KEY_ESP32,
    KEY_SRC_CMAKE,
)
from esphome.components.esp32_wifi import nvs_table_source
from esphome.core import CORE

WIFI = "wifi:\n  ssid: test\n  password: testtest1\n"
ESPNOW = "espnow:\n  channel: 1\n"


def test_table_belongs_to_recommended_idf() -> None:
    """A change of the recommended ESP-IDF version needs a new table."""
    version, _ = nvs_table_source()
    recommended = ESP_IDF_FRAMEWORK_VERSION_LOOKUP["recommended"]
    assert version == recommended, (
        f"The Wi-Fi settings table was made from ESP-IDF {version}, but {recommended} is recommended. Run "
        "script/generate_wifi_nvs_table.py with the path of the new ESP-IDF and follow the notes in it, or the "
        "ESP32-C3 loses 4.7 kB of RAM."
    )


@pytest.mark.parametrize(
    ("variant", "framework", "toolchain", "component", "used"),
    [
        pytest.param("esp32c3", "esp-idf", "esp-idf", WIFI, True, id="wifi"),
        pytest.param("esp32c3", "esp-idf", "esp-idf", ESPNOW, True, id="espnow"),
        pytest.param("esp32c3", "esp-idf", "esp-idf", WIFI + ESPNOW, True, id="both"),
        pytest.param("esp32c3", "esp-idf", "platformio", WIFI, False, id="platformio"),
        pytest.param("esp32c3", "arduino", "esp-idf", WIFI, False, id="arduino"),
        pytest.param("esp32", "esp-idf", "esp-idf", WIFI, False, id="esp32"),
        pytest.param("esp32c6", "esp-idf", "esp-idf", WIFI, False, id="esp32c6"),
        pytest.param(
            "esp32c3",
            "esp-idf\n    version: 6.1.0",
            "esp-idf",
            WIFI,
            False,
            id="other-idf",
        ),
    ],
)
def test_table_only_where_it_was_made_for(
    tmp_path: Path,
    generate_main: Callable[[str | Path], str],
    variant: str,
    framework: str,
    toolchain: str,
    component: str,
    used: bool,
) -> None:
    """The table is offered to CMake once, with the hash of its library, and only on a matching build."""
    path = tmp_path / "test.yaml"
    path.write_text(
        f"esphome:\n  name: test\nesp32:\n  variant: {variant}\n  toolchain: {toolchain}\n"
        f"  framework:\n    type: {framework}\n{component}",
        encoding="utf-8",
    )
    generate_main(path)
    blocks = [
        block
        for block in CORE.data[KEY_ESP32][KEY_SRC_CMAKE]
        if "USE_ESP32_WIFI_NVS_TABLE" in block
    ]
    assert len(blocks) == int(used)
    assert all(f'"{nvs_table_source()[1]}"' in block for block in blocks)

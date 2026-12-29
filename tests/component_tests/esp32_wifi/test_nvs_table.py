"""Tests for the Wi-Fi driver settings table that is read from flash."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components import esp32_wifi
from esphome.components.esp32 import (
    ESP_IDF_FRAMEWORK_VERSION_LOOKUP,
    KEY_ESP32,
    KEY_SRC_CMAKE,
    VARIANTS,
    variant_has_wifi,
)
import esphome.config_validation as cv
from esphome.core import CORE

WIFI = "wifi:\n  ssid: test\n  password: testtest1\n"
ESPNOW = "espnow:\n  channel: 1\n"


def test_every_wifi_chip_is_listed() -> None:
    """A chip that is left out would silently keep the table in RAM."""
    chips = {variant for variant in VARIANTS if variant_has_wifi(variant)}
    newest = max(esp32_wifi.CHECKED_LIBRARIES, key=cv.Version.parse)
    assert set(esp32_wifi.CHECKED_LIBRARIES[newest]) == chips


def test_recommended_idf_is_listed() -> None:
    """A new recommended ESP-IDF version would silently keep the table in RAM."""
    version = str(ESP_IDF_FRAMEWORK_VERSION_LOOKUP["recommended"])
    assert version in esp32_wifi.CHECKED_LIBRARIES, (
        f"run script/check_esp32_wifi_libraries.py {version}"
    )


@pytest.mark.parametrize(
    ("variant", "framework", "toolchain", "component", "used"),
    [
        pytest.param("esp32c3", "esp-idf", "esp-idf", WIFI, True, id="wifi"),
        pytest.param("esp32c3", "esp-idf", "esp-idf", ESPNOW, True, id="espnow"),
        pytest.param("esp32c3", "esp-idf", "esp-idf", WIFI + ESPNOW, True, id="both"),
        pytest.param("esp32c3", "esp-idf", "platformio", WIFI, False, id="platformio"),
        pytest.param("esp32c3", "arduino", "esp-idf", WIFI, True, id="arduino"),
        pytest.param("esp32h2", "esp-idf", "esp-idf", "", False, id="no wifi"),
        pytest.param(
            "esp32c3",
            "esp-idf\n    version: 6.1.0",
            "esp-idf",
            WIFI,
            False,
            id="older-idf",
        ),
        pytest.param(
            "esp32c3",
            "esp-idf\n    version: 6.1.2\n    source: https://example.com/esp-idf.zip",
            "esp-idf",
            WIFI,
            False,
            id="newer-idf",
        ),
    ],
)
def test_table_used(
    tmp_path: Path,
    generate_main: Callable[[str | Path], str],
    variant: str,
    framework: str,
    toolchain: str,
    component: str,
    used: bool,
) -> None:
    """CMake makes the table once, and only on a build whose library this was tested with."""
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
    script = Path(esp32_wifi.__file__).parent / "make_nvs_table.py"
    assert all(f'"{script.as_posix()}"' in block for block in blocks)
    # The library of another ESP-IDF source with the same version number is refused
    library = esp32_wifi.CHECKED_LIBRARIES["6.1.1"][variant.upper()] if used else ""
    assert all(f'STREQUAL "{library}"' in block for block in blocks)


@pytest.mark.parametrize(
    ("strict", "severity"), [("", "WARNING"), ("1", "FATAL_ERROR")]
)
def test_severity(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    strict: str,
    severity: str,
) -> None:
    """A library the script cannot read fails our test builds, but not a user's build."""
    monkeypatch.setenv("ESPHOME_LDGEN_STRICT", strict)
    path = tmp_path / "test.yaml"
    path.write_text(
        "esphome:\n  name: test\nesp32:\n  variant: esp32c3\n  framework:\n    type: esp-idf\n"
        + WIFI,
        encoding="utf-8",
    )
    generate_main(path)
    assert any(
        f'message({severity} "Wi-Fi settings table' in block
        for block in CORE.data[KEY_ESP32][KEY_SRC_CMAKE]
    )

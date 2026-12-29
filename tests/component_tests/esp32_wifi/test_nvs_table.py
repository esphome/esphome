"""Tests for the Wi-Fi driver settings table that is read from flash."""

from collections.abc import Callable
from pathlib import Path
from unittest.mock import PropertyMock, patch

import pytest

from esphome.components import esp32_wifi
from esphome.components.esp32 import KEY_ESP32, KEY_SRC_CMAKE
import esphome.config_validation as cv
from esphome.core import CORE

WIFI = "wifi:\n  ssid: test\n  password: testtest1\n"
ESPNOW = "espnow:\n  channel: 1\n"


@pytest.mark.parametrize(
    ("variant", "framework", "toolchain", "component", "used"),
    [
        pytest.param("esp32c3", "esp-idf", "esp-idf", WIFI, True, id="wifi"),
        pytest.param("esp32c3", "esp-idf", "esp-idf", ESPNOW, True, id="espnow"),
        pytest.param("esp32c3", "esp-idf", "esp-idf", WIFI + ESPNOW, True, id="both"),
        pytest.param("esp32c3", "esp-idf", "platformio", WIFI, False, id="platformio"),
        pytest.param("esp32c3", "arduino", "esp-idf", WIFI, True, id="arduino"),
        pytest.param("esp32", "esp-idf", "esp-idf", WIFI, True, id="esp32"),
        pytest.param("esp32c6", "esp-idf", "esp-idf", WIFI, True, id="esp32c6"),
        pytest.param(
            "esp32c3",
            "esp-idf\n    version: 6.1.0",
            "esp-idf",
            WIFI,
            False,
            id="older-idf",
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
    assert all("message(WARNING" in block for block in blocks)


def test_test_build_fails_without_table() -> None:
    """A library that the script cannot read has to show up in CI."""
    CORE.testing_mode = True
    try:
        with (
            patch.object(esp32_wifi, "add_src_cmake") as add_src_cmake,
            patch.object(esp32_wifi, "get_esp32_variant", return_value="ESP32C3"),
            patch.object(esp32_wifi, "idf_version", return_value=cv.Version(6, 1, 1)),
            patch.object(
                type(CORE), "using_toolchain_esp_idf", PropertyMock(return_value=True)
            ),
        ):
            esp32_wifi._use_flash_nvs_table()
    finally:
        CORE.testing_mode = False
    assert "message(FATAL_ERROR" in add_src_cmake.call_args.args[0]

"""Tests for the Wi-Fi driver settings table that is read from flash."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components import esp32_wifi
from esphome.components.esp32 import (
    ARDUINO_FRAMEWORK_VERSION_LOOKUP,
    ARDUINO_IDF_VERSION_LOOKUP,
    ESP_IDF_FRAMEWORK_VERSION_LOOKUP,
    KEY_ESP32,
    KEY_SRC_CMAKE,
    VARIANTS,
    idf_version,
    variant_has_wifi,
)
import esphome.config_validation as cv
from esphome.core import CORE

WIFI = "wifi:\n  ssid: test\n  password: testtest1\n"
ESPNOW = "espnow:\n  channel: 1\n"


@pytest.mark.parametrize(
    "version",
    [
        ESP_IDF_FRAMEWORK_VERSION_LOOKUP["recommended"],
        ARDUINO_IDF_VERSION_LOOKUP[ARDUINO_FRAMEWORK_VERSION_LOOKUP["recommended"]],
    ],
    ids=["esp-idf", "arduino"],
)
def test_recommended_idf_is_listed(version: cv.Version) -> None:
    """A version or chip that is left out would silently keep the table in RAM."""
    chips = {variant for variant in VARIANTS if variant_has_wifi(variant)}
    assert set(esp32_wifi.CHECKED_LIBRARIES.get(str(version), {})) == chips, (
        f"check the Wi-Fi libraries of ESP-IDF {version} and add them to checked_libraries.py"
    )


@pytest.fixture
def nvs_blocks(
    tmp_path: Path, generate_main: Callable[[str | Path], str]
) -> Callable[..., list[str]]:
    """Return a function that gives the CMake code for the table in a build of the given components."""

    def blocks(
        components: str = WIFI,
        variant: str = "esp32c3",
        framework: str = "esp-idf",
        toolchain: str = "esp-idf",
    ) -> list[str]:
        path = tmp_path / "test.yaml"
        path.write_text(
            f"esphome:\n  name: test\nesp32:\n  variant: {variant}\n  toolchain: {toolchain}\n"
            f"  framework:\n    type: {framework}\n{components}",
            encoding="utf-8",
        )
        generate_main(path)
        cmake = CORE.data[KEY_ESP32][KEY_SRC_CMAKE]
        return [block for block in cmake if "USE_ESP32_WIFI_NVS_TABLE" in block]

    return blocks


@pytest.mark.parametrize(
    "options",
    [
        pytest.param({}, id="wifi"),
        pytest.param({"components": ESPNOW}, id="espnow"),
        pytest.param({"components": WIFI + ESPNOW}, id="both"),
        pytest.param({"framework": "arduino"}, id="arduino"),
    ],
)
def test_table_used(
    nvs_blocks: Callable[..., list[str]], options: dict[str, str]
) -> None:
    """CMake makes the table once, and only from the library that was checked."""
    (block,) = nvs_blocks(**options)
    script = Path(esp32_wifi.__file__).parent / "make_nvs_table.py"
    assert f'"{script.as_posix()}"' in block
    # The library of another ESP-IDF source with the same version number is refused
    library = esp32_wifi.CHECKED_LIBRARIES[str(idf_version())]["ESP32C3"]
    assert f'STREQUAL "{library}"' in block


@pytest.mark.parametrize(
    "options",
    [
        pytest.param({"toolchain": "platformio"}, id="platformio"),
        pytest.param({"components": "", "variant": "esp32h2"}, id="no-wifi"),
        pytest.param({"framework": "esp-idf\n    version: 6.1.0"}, id="unlisted-idf"),
    ],
)
def test_table_not_used(
    nvs_blocks: Callable[..., list[str]], options: dict[str, str]
) -> None:
    """Any other build keeps the table in RAM."""
    assert not nvs_blocks(**options)


@pytest.mark.parametrize(
    ("strict", "severity"), [("", "WARNING"), ("1", "FATAL_ERROR")]
)
def test_severity(
    nvs_blocks: Callable[..., list[str]],
    monkeypatch: pytest.MonkeyPatch,
    strict: str,
    severity: str,
) -> None:
    """A library the script cannot read fails our test builds, but not a user's build."""
    monkeypatch.setenv("ESPHOME_LDGEN_STRICT", strict)
    (block,) = nvs_blocks()
    assert f'message({severity} "Wi-Fi settings table' in block

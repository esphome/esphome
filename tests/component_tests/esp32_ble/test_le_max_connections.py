"""Tests for the ESP LE controller's connection limit."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE

FRAMEWORK = "{type: esp-idf, version: 6.1.1}"


@pytest.mark.parametrize(
    ("variant", "components", "expected"),
    [
        pytest.param("esp32c6", "esp32_ble_tracker: {}\n", 3, id="c6_default"),
        pytest.param(
            "esp32c6",
            "esp32_ble:\n  max_connections: 5\nesp32_ble_tracker: {}\n",
            5,
            id="c6_five",
        ),
        pytest.param(
            "esp32h2",
            "esp32_ble:\n  max_connections: 4\nesp32_ble_tracker: {}\n",
            4,
            id="h2",
        ),
        pytest.param(
            "esp32c5",
            "esp32_ble:\n  max_connections: 9\nesp32_ble_tracker: {}\n",
            9,
            id="c5_esphome_max",
        ),
        pytest.param(
            "esp32c61",
            "esp32_ble:\n  max_connections: 5\nesp32_ble_tracker: {}\n",
            5,
            id="c61",
        ),
        pytest.param(
            "esp32h21",
            "esp32_ble:\n  max_connections: 5\nesp32_ble_tracker: {}\n",
            5,
            id="h21",
        ),
        pytest.param("esp32c2", "esp32_ble_tracker: {}\n", None, id="c2"),
        pytest.param("esp32c3", "esp32_ble_tracker: {}\n", None, id="c3"),
        pytest.param("esp32", "esp32_ble_tracker: {}\n", None, id="esp32"),
    ],
)
def test_le_max_connections(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    variant: str,
    components: str,
    expected: int | None,
) -> None:
    """The ESP LE controllers get max_connections; the others keep their own options."""
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: {variant}\n"
        f"  framework: {FRAMEWORK}\n\n{components}"
    )
    generate_main(config)
    options = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert options.get("CONFIG_BT_LE_MAX_CONNECTIONS") == expected

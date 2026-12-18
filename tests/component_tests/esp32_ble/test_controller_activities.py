"""Tests for sizing the C3/S3 controller's activity slots."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32 import RawSdkconfigValue
from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE

FRAMEWORK = "{type: esp-idf, version: 6.1.1}"


@pytest.mark.parametrize(
    ("variant", "framework", "components", "expected"),
    [
        pytest.param("esp32c3", FRAMEWORK, "esp32_ble_tracker: {}\n", 4, id="scan"),
        pytest.param(
            "esp32s3",
            FRAMEWORK,
            "esp32_ble:\n  max_connections: 5\nesp32_ble_tracker: {}\n",
            6,
            id="scan_five_connections",
        ),
        pytest.param(
            "esp32c3",
            FRAMEWORK,
            "esp32_ble:\n  advertising: true\n",
            5,
            id="advertising",
        ),
        pytest.param(
            "esp32c3",
            FRAMEWORK,
            "esp32_ble_tracker: {}\nesp32_ble_server: {}\n",
            6,
            id="scan_and_server",
        ),
        pytest.param(
            "esp32c3",
            FRAMEWORK,
            "esp32_ble_beacon:\n  type: iBeacon\n"
            "  uuid: c29ce823-e67a-4e71-bff2-abaa32e77a98\n",
            5,
            id="beacon",
        ),
        pytest.param(
            "esp32c3",
            FRAMEWORK,
            "esp32_ble:\n  max_connections: 9\nesp32_ble_tracker: {}\n"
            "esp32_ble_server: {}\n",
            10,
            id="capped",
        ),
        pytest.param(
            "esp32c3",
            "{type: esp-idf, version: 6.1.1,"
            ' sdkconfig_options: {CONFIG_BT_CTRL_BLE_MAX_ACT: "8"}}',
            "esp32_ble_tracker: {}\n",
            RawSdkconfigValue("8"),
            id="user_override",
        ),
        pytest.param(
            "esp32c3",
            "{type: esp-idf, version: 6.1.1,"
            " sdkconfig_options: {CONFIG_BT_BLE_50_FEATURES_SUPPORTED: y}}",
            "esp32_ble_tracker: {}\n",
            None,
            id="ble50_keeps_default",
        ),
        pytest.param("esp32", FRAMEWORK, "esp32_ble_tracker: {}\n", None, id="esp32"),
        pytest.param("esp32c6", FRAMEWORK, "esp32_ble_tracker: {}\n", None, id="c6"),
    ],
)
def test_controller_activities(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    variant: str,
    framework: str,
    components: str,
    expected: int | RawSdkconfigValue | None,
) -> None:
    """Connections plus one scan and two for advertising, unless the user or BLE 5.0 says otherwise."""
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: {variant}\n"
        f"  framework: {framework}\n\n{components}"
    )
    generate_main(config)
    options = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert options.get("CONFIG_BT_CTRL_BLE_MAX_ACT") == expected

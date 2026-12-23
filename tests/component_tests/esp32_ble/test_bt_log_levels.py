"""Tests for the Bluedroid log levels esp32_ble keeps."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.components.esp32_ble import BTLoggers
from esphome.core import CORE
from tests.component_tests.esp32_ble import GATT_CLIENTS

FRAMEWORK = "{type: esp-idf, version: 6.1.1}"
PROXY = GATT_CLIENTS["bluetooth_proxy"]


@pytest.mark.parametrize(
    ("components", "level"),
    [
        # Nothing asks for L2CAP logs, so they are off
        pytest.param("esp32_ble_tracker: {}\n", "NONE", id="tracker"),
        # The proxy keeps L2CAP errors, not the warning for every refused connection parameter update
        pytest.param(PROXY, "ERROR", id="proxy"),
        # An esp32_ble block above the proxy is set up first; the proxy's loggers still count
        pytest.param("esp32_ble: {}\n\n" + PROXY, "ERROR", id="esp32_ble_first"),
        # With disable_bt_logs off, ESP-IDF's own level applies
        pytest.param(
            "esp32_ble:\n  disable_bt_logs: false\n\n" + PROXY,
            None,
            id="proxy_all_logs",
        ),
    ],
)
def test_l2cap_log_level(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    components: str,
    level: str | None,
) -> None:
    """Only the expected L2CAP log level is set."""
    config = tmp_path / "test.yaml"
    config.write_text(
        "esphome:\n  name: test\n\nesp32:\n  variant: esp32\n"
        f"  framework: {FRAMEWORK}\n\n{components}"
    )
    generate_main(config)
    options = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    prefix = f"{BTLoggers.L2CAP.value}_"
    assert {
        name for name, value in options.items() if name.startswith(prefix) and value
    } == ({prefix + level} if level else set())

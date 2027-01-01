"""Tests for when the scan pause defines are emitted."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE

_WIFI = "wifi:\n  ssid: test\n  password: test12345\n"
_HOSTED = (
    "\nesp32_hosted:\n  variant: ESP32C6\n  reset_pin: GPIO54\n  cmd_pin: GPIO19\n  clk_pin: GPIO18\n"
    "  d0_pin: GPIO14\n  d1_pin: GPIO15\n  d2_pin: GPIO16\n  d3_pin: GPIO17\n"
)


@pytest.mark.parametrize(
    ("network", "tracker", "variant", "expected"),
    [
        pytest.param(_WIFI, "{}", "esp32", True, id="default"),
        pytest.param(
            _WIFI, "\n  wifi_congestion_pause: false", "esp32", False, id="off"
        ),
        pytest.param("", "{}", "esp32", False, id="no_wifi"),
        pytest.param(
            "", "\n  wifi_congestion_pause: true", "esp32", False, id="no_wifi_explicit"
        ),
        pytest.param(_WIFI + _HOSTED, "{}", "esp32p4", False, id="hosted_wifi"),
    ],
)
def test_scan_pause_defines(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    network: str,
    tracker: str,
    variant: str,
    expected: bool,
) -> None:
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: {variant}\n  framework:\n    type: esp-idf\n\n"
        f"{network}\nesp32_ble_tracker: {tracker}\n"
    )
    generate_main(config)
    defines = {define.name for define in CORE.defines}
    assert ("USE_ESP32_BLE_TRACKER_SCAN_PAUSE" in defines) is expected
    assert ("USE_WIFI_TX_BACKLOG" in defines) is expected

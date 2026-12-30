"""Tests for when the scan pause defines are emitted."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.esp32_ble_tracker import (
    CONF_PAUSE_TIME,
    CONF_SCAN_PAUSE,
    CONFIG_SCHEMA,
)
from esphome.const import CONF_MODE, PlatformFramework
from esphome.core import CORE

from ..types import SetCoreConfigCallable

_WIFI = "wifi:\n  ssid: test\n  password: test12345\n"
_HOSTED = (
    "\nesp32_hosted:\n  variant: ESP32C6\n  reset_pin: GPIO54\n  cmd_pin: GPIO19\n  clk_pin: GPIO18\n"
    "  d0_pin: GPIO14\n  d1_pin: GPIO15\n  d2_pin: GPIO16\n  d3_pin: GPIO17\n"
)


@pytest.fixture
def generate_tracker(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> Callable[..., dict[str, str]]:
    """Generate an ESP-IDF build with the given network and tracker blocks; return its defines."""

    def generate(network: str, tracker: str, variant: str = "esp32") -> dict[str, str]:
        config = tmp_path / "test.yaml"
        config.write_text(
            f"esphome:\n  name: test\n\nesp32:\n  variant: {variant}\n  framework:\n    type: esp-idf\n\n"
            f"{network}\nesp32_ble_tracker: {tracker}\n"
        )
        generate_main(config)
        return {define.name: str(define.value) for define in CORE.defines}

    return generate


def test_scan_pause_off_with_hosted_wifi(
    generate_tracker: Callable[..., dict[str, str]],
) -> None:
    """A hosted Wi-Fi coprocessor has no send-done callback, so the pause stays out."""
    defines = generate_tracker(_WIFI + _HOSTED, "{}", variant="esp32p4")
    assert not any(
        "SCAN_PAUSE" in name or name == "USE_WIFI_TX_BACKLOG" for name in defines
    )


@pytest.mark.parametrize(
    ("network", "tracker", "expected"),
    [
        pytest.param(_WIFI, "{}", ("5000", "5000"), id="default"),
        pytest.param(
            _WIFI,
            "\n  scan_pause:\n    scan_time: 8s\n    pause_time: 3s",
            ("8000", "3000"),
            id="times",
        ),
        pytest.param(_WIFI, "\n  scan_pause:\n    mode: never", None, id="never"),
        pytest.param("", "{}", None, id="no_wifi"),
        # A shared package may set it on a board without Wi-Fi
        pytest.param(
            "", "\n  scan_pause:\n    pause_time: 3s", None, id="no_wifi_explicit"
        ),
    ],
)
def test_scan_pause_defines(
    generate_tracker: Callable[..., dict[str, str]],
    network: str,
    tracker: str,
    expected: tuple[str, str] | None,
) -> None:
    defines = generate_tracker(network, tracker)
    if expected is None:
        assert not any(
            "SCAN_PAUSE" in name or name == "USE_WIFI_TX_BACKLOG" for name in defines
        )
        return
    assert {
        "USE_ESP32_BLE_TRACKER_SCAN_PAUSE",
        "USE_WIFI_TX_BACKLOG",
    } <= defines.keys()
    assert (
        defines["ESPHOME_ESP32_BLE_TRACKER_SCAN_PAUSE_SCAN_MS"],
        defines["ESPHOME_ESP32_BLE_TRACKER_SCAN_PAUSE_PAUSE_MS"],
    ) == expected


def test_never_rejects_times(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    CORE.loaded_integrations.add("wifi")
    with pytest.raises(cv.Invalid, match="pause_time"):
        CONFIG_SCHEMA({CONF_SCAN_PAUSE: {CONF_MODE: "never", CONF_PAUSE_TIME: "3s"}})

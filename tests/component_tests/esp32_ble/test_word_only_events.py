"""Tests for the word-only IRAM gate on the Bluetooth event pool."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import word_only_features
from esphome.components.esp32_ble import queue_reserve
from esphome.core import CORE

FRAMEWORK = "{type: esp-idf, version: 6.1.1}"
GATE = "USE_ESP32_BLE_WORD_ONLY_EVENTS"


CLIENTS = "esp32_ble:\n  max_connections: 7\n\nble_client:\n" + "".join(
    f"  - mac_address: AA:BB:CC:DD:EE:0{index}\n" for index in range(1, 7)
)


@pytest.mark.parametrize(
    ("variant", "extra", "reserve", "queue_size", "features", "reserved"),
    [
        # At least 16 and up to 87 events with the heap block header; the queue's two slot arrays are reserved
        pytest.param(
            "esp32", "", 16, 88, {GATE: (16 * 88, 87 * 88)}, 2 * (352 + 4), id="esp32"
        ),
        # With PSRAM the events go to PSRAM, but the longer queue's slot arrays are still word-only
        pytest.param("esp32", "psram:\n", 16, 100, {}, 2 * (400 + 4), id="esp32_psram"),
        # Other variants have no word-only heap
        pytest.param("esp32s3", "", 16, 88, {}, 0, id="esp32s3"),
        pytest.param("esp32c3", "", 16, 88, {}, 0, id="esp32c3"),
        # Six clients grow the queue by the extra reserve, keeping the advertisement share; TLSF rounds the
        # larger slot arrays up to its 32-byte size class
        pytest.param(
            "esp32",
            CLIENTS,
            46,
            118,
            {GATE: (16 * 88, 117 * 88)},
            2 * (480 + 4),
            id="six",
        ),
        pytest.param(
            "esp32", "psram:\n" + CLIENTS, 46, 130, {}, 2 * (544 + 4), id="six_psram"
        ),
        # The server gets every disconnect too, and can take links up to max_connections
        pytest.param(
            "esp32",
            CLIENTS + "esp32_ble_server: {}\n",
            60,
            132,
            {GATE: (16 * 88, 131 * 88)},
            2 * (544 + 4),
            id="six_and_server",
        ),
    ],
)
def test_word_only_event_pool(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    variant: str,
    extra: str,
    reserve: int,
    queue_size: int,
    features: dict[str, tuple[int, int]],
    reserved: int,
) -> None:
    """The queue length and reserve go to ble.h, and only the original ESP32 without PSRAM asks for the word-only
    pool."""
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: {variant}\n"
        f"  framework: {FRAMEWORK}\n\n{extra}esp32_ble_tracker: {{}}\n"
    )
    generate_main(config)
    defines = {define.name: str(define.value) for define in CORE.defines}
    assert defines["ESPHOME_ESP32_BLE_QUEUE_RESERVE"] == str(reserve)
    assert defines["ESPHOME_ESP32_BLE_QUEUE_SIZE"] == str(queue_size)
    assert word_only_features.costs(32 * 1024) == (features, reserved)


@pytest.mark.parametrize(
    ("clients", "server", "max_connections", "reserve"),
    [
        pytest.param(0, False, 3, 16, id="none"),
        # The bluetooth_proxy default: 3 disconnects and a CLOSE per link, plus a scan stop and restart
        pytest.param(3, False, 3, 16, id="three"),
        pytest.param(4, False, 4, 24, id="four"),
        pytest.param(6, False, 6, 46, id="six"),
        # A server alone keeps the minimum
        pytest.param(0, True, 3, 16, id="server"),
        # The server registration gets every disconnect too, and takes links up to max_connections
        pytest.param(3, True, 3, 19, id="three_and_server"),
        pytest.param(6, True, 7, 60, id="six_and_server"),
        pytest.param(6, True, 8, 68, id="six_and_server_eight_links"),
        # Links are capped at the most Bluedroid allows; the server registration still counts
        pytest.param(9, False, 9, 94, id="nine"),
        pytest.param(9, True, 9, 103, id="nine_and_server"),
        pytest.param(12, False, 9, 94, id="capped"),
    ],
)
def test_queue_reserve(
    clients: int, server: bool, max_connections: int, reserve: int
) -> None:
    """The reserve covers every link dropping at once, each disconnect sent to every GATT registration."""
    assert queue_reserve(clients, server, max_connections) == reserve

"""Tests for the word-only IRAM gate on the Bluetooth event pool."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE

FRAMEWORK = "{type: esp-idf, version: 6.1.1}"
GATE = "USE_ESP32_BLE_WORD_ONLY_EVENTS"


@pytest.mark.parametrize(
    ("variant", "extra", "gated"),
    [
        pytest.param("esp32", "", True, id="esp32"),
        pytest.param("esp32", "psram:\n", False, id="esp32_psram"),
        pytest.param("esp32s3", "", False, id="esp32s3"),
        pytest.param("esp32c3", "", False, id="esp32c3"),
    ],
)
def test_word_only_event_gate(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    variant: str,
    extra: str,
    gated: bool,
) -> None:
    """Only the original ESP32 without PSRAM asks the link whether the event pool fits its IRAM heap."""
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: {variant}\n"
        f"  framework: {FRAMEWORK}\n\n{extra}esp32_ble_tracker: {{}}\n"
    )
    generate_main(config)
    data = CORE.data.get("word_only_features")
    queue_size = 100 if extra else 88
    # ble.h takes the queue size from here
    defines = {define.name: define.value for define in CORE.defines}
    assert str(defines["ESPHOME_ESP32_BLE_QUEUE_SIZE"]) == str(queue_size)
    if gated:
        # 87 events with the heap block header; the queue's two slot arrays are reserved
        assert data.features == {GATE: 87 * 88}
        assert data.reserved == 2 * (352 + 4)
    else:
        assert data is None or GATE not in data.features
    if variant == "esp32" and extra:
        # With PSRAM the slot arrays are still word-only; the events stay put
        assert data.reserved == 2 * (400 + 4)

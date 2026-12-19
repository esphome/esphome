"""Tests for the word-only IRAM gate on the Bluetooth event pool."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE

FRAMEWORK = "{type: esp-idf, version: 6.1.1}"
GATE = "USE_ESP32_BLE_WORD_ONLY_EVENTS"


@pytest.mark.parametrize(
    ("variant", "extra", "queue_size", "features", "reserved"),
    [
        # 87 events with the heap block header; the queue's two slot arrays are reserved
        pytest.param("esp32", "", 88, {GATE: 87 * 88}, 2 * (352 + 4), id="esp32"),
        # With PSRAM the events stay put, but the longer queue's slot arrays are still word-only
        pytest.param("esp32", "psram:\n", 100, {}, 2 * (400 + 4), id="esp32_psram"),
        # Other variants have no word-only heap
        pytest.param("esp32s3", "", 88, None, None, id="esp32s3"),
        pytest.param("esp32c3", "", 88, None, None, id="esp32c3"),
    ],
)
def test_word_only_event_pool(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    variant: str,
    extra: str,
    queue_size: int,
    features: dict[str, int] | None,
    reserved: int | None,
) -> None:
    """The queue length goes to ble.h, and only the original ESP32 without PSRAM asks for the word-only pool."""
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: {variant}\n"
        f"  framework: {FRAMEWORK}\n\n{extra}esp32_ble_tracker: {{}}\n"
    )
    generate_main(config)
    defines = {define.name: str(define.value) for define in CORE.defines}
    assert defines["ESPHOME_ESP32_BLE_QUEUE_SIZE"] == str(queue_size)
    data = CORE.data.get("word_only_features")
    assert getattr(data, "features", None) == features
    assert getattr(data, "reserved", None) == reserved

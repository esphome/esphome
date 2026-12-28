"""Tests for the word-only IRAM gate on the received packet pool."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import word_only_features

GATE = "USE_ESPNOW_WORD_ONLY_PACKETS"


@pytest.mark.parametrize(
    ("variant", "extra", "options", "features"),
    [
        # 15 packets of the payload, 36 bytes of packet fields and the heap block header, in whole words
        pytest.param("esp32", "", "", {GATE: 15 * 292}, id="esp32"),
        pytest.param("esp32", "psram:\n", "", {}, id="esp32_psram"),
        pytest.param("esp32", "", "  max_payload_size: 1470\n", {}, id="esp32_v2"),
        pytest.param("esp32s3", "", "", {}, id="esp32s3"),
    ],
)
def test_word_only_packets(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    variant: str,
    extra: str,
    options: str,
    features: dict[str, int],
) -> None:
    """Only the original ESP32 without PSRAM asks for the word-only pool, and not for v2 payloads."""
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: {variant}\n"
        f"  framework: {{type: esp-idf, version: 6.1.1}}\n\n{extra}"
        f"espnow:\n  channel: 1\n{options}"
    )
    generate_main(config)
    assert word_only_features.costs(32 * 1024)[0] == features

"""Tests for the word-only IRAM gates on the packet queues."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import word_only_features

PACKETS = {"USE_ESPNOW_WORD_ONLY_PACKETS": 15 * 292}
SLOTS = {"USE_ESPNOW_WORD_ONLY_SLOTS": 4 * 68}


@pytest.mark.parametrize(
    ("variant", "extra", "options", "features"),
    [
        pytest.param("esp32", "", "", SLOTS | PACKETS, id="esp32"),
        pytest.param("esp32", "psram:\n", "", SLOTS, id="esp32_psram"),
        pytest.param("esp32", "", "  max_payload_size: 1470\n", SLOTS, id="esp32_v2"),
        pytest.param("esp32s3", "", "", {}, id="esp32s3"),
        pytest.param(
            "esp32",
            "",
            "  on_receive:\n    - logger.log: got\n",
            SLOTS | PACKETS,
            id="handler_without_wait",
        ),
        pytest.param(
            "esp32",
            "",
            "  on_receive:\n    - delay: 1s\n",
            SLOTS,
            id="on_receive_waits",
        ),
        pytest.param(
            "esp32",
            "",
            "  on_broadcast:\n    - delay: 1s\n",
            SLOTS,
            id="on_broadcast_waits",
        ),
        pytest.param(
            "esp32",
            "",
            "  on_unknown_peer:\n    - delay: 1s\n",
            SLOTS,
            id="on_unknown_peer_waits",
        ),
    ],
)
def test_word_only_memory(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    variant: str,
    extra: str,
    options: str,
    features: dict[str, int],
) -> None:
    """Packets need the original ESP32 without PSRAM, v1 payloads and handlers that do not wait."""
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: {variant}\n"
        f"  framework: {{type: esp-idf, version: 6.1.1}}\n\nlogger:\n\n{extra}"
        f"espnow:\n  channel: 1\n{options}"
    )
    generate_main(config)
    assert word_only_features.costs(32 * 1024)[0] == features

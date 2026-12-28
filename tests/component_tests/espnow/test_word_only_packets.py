"""Tests for the word-only IRAM gate on the received packet pool."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import word_only_features
from esphome.core import CORE

GATE = "USE_ESPNOW_WORD_ONLY_PACKETS"


@pytest.mark.parametrize(
    ("variant", "extra", "options", "features"),
    [
        # 15 packets with the heap block header, and the free list's slot array
        pytest.param("esp32", "", "", {GATE: 15 * 292 + 68}, id="esp32"),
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


@pytest.mark.parametrize(
    ("handlers", "kept"),
    [
        pytest.param("", False, id="no_handler"),
        pytest.param("  on_receive:\n    - logger.log: got\n", False, id="sync"),
        pytest.param("  on_receive:\n    - delay: 1s\n", True, id="on_receive"),
        pytest.param("  on_broadcast:\n    - delay: 1s\n", True, id="on_broadcast"),
        pytest.param(
            "  on_unknown_peer:\n    - delay: 1s\n", True, id="on_unknown_peer"
        ),
        pytest.param(
            "  on_receive:\n    - logger.log: got\n"
            "    - if:\n        condition:\n          lambda: return true;\n"
            "        then:\n          - espnow.send:\n"
            "              address: 11:22:33:44:55:66\n              data: hi\n",
            True,
            id="nested_send",
        ),
    ],
)
def test_received_packet_kept_for_waiting_actions(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    handlers: str,
    kept: bool,
) -> None:
    """Only a handler with an action that waits needs the packet after it returns."""
    config = tmp_path / "test.yaml"
    config.write_text(
        "esphome:\n  name: test\n\nesp32:\n  variant: esp32\n"
        "  framework: {type: esp-idf, version: 6.1.1}\n\nlogger:\n\n"
        f"espnow:\n  channel: 1\n{handlers}"
    )
    generate_main(config)
    defines = {define.name for define in CORE.defines}
    assert ("USE_ESPNOW_KEEP_RECEIVED_PACKET" in defines) is kept

"""Tests for what the synchronous ESP32 publish needs."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE


@pytest.mark.parametrize(
    ("config_file", "error"),
    [
        (
            "idf_5_4_sync.yaml",
            "MQTT needs ESP-IDF 5.5.1 or later (Arduino 3.3.1 or later), got ESP-IDF 5.4.2",
        ),
        ("idf_5_4_async.yaml", None),
        ("sync_lwip_tcp.yaml", "MQTT on ESP32 needs socket implementation"),
    ],
)
def test_sync_publish_requirements(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
    config_file: str,
    error: str | None,
) -> None:
    """The busy check needs ESP-IDF 5.5.1 and a socket implementation with fast select."""
    CORE.config_path = component_config_path(config_file)

    assert (read_config({}) is None) is (error is not None)
    out = capsys.readouterr().out
    if error is not None:
        assert error in out
    else:
        assert "MQTT needs" not in out and "MQTT on ESP32 needs" not in out

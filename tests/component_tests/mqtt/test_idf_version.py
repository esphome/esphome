"""Tests for the ESP-IDF version the synchronous ESP32 publish needs."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE


@pytest.mark.parametrize(
    ("config_file", "rejected"),
    [("idf_5_4_sync.yaml", True), ("idf_5_4_async.yaml", False)],
)
def test_sync_publish_needs_idf_5_5_1(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
    config_file: str,
    rejected: bool,
) -> None:
    """Before ESP-IDF 5.5.1 only idf_send_async builds, since esp-mqtt lacks the transport lookup."""
    CORE.config_path = component_config_path(config_file)

    assert (read_config({}) is None) is rejected
    out = capsys.readouterr().out
    assert ("MQTT needs ESP-IDF 5.5.1 or later" in out) is rejected
    assert ("got ESP-IDF 5.4.2" in out) is rejected

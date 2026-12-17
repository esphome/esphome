"""Tests for the network timeout and watchdog scope of the synchronous ESP32 publish."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE

CONFIG = """\
esphome:
  name: test

esp32:
  board: esp32dev
  framework:
    type: esp-idf
  watchdog_timeout: {watchdog}

wifi:
  ssid: test
  password: testtest

mqtt:
  broker: 192.168.1.2
  idf_send_async: {send_async}
"""


@pytest.mark.parametrize(
    ("watchdog", "send_async", "timeout", "wdt_scope"),
    [
        # The loop feeds the watchdog every fifth of it, so a call can start that late
        ("5s", "false", "3000", "12000"),
        ("10s", "false", "3000", "13000"),
        ("13s", "false", "3000", "13600"),
        ("14s", "false", "3000", None),
        ("0s", "false", "3000", None),
        ("5s", "true", None, None),
    ],
)
def test_sync_publish_defines(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    watchdog: str,
    send_async: str,
    timeout: str | None,
    wdt_scope: str | None,
) -> None:
    """The scope is only compiled in when a stalled call could outlast the task watchdog."""
    path = tmp_path / "test.yaml"
    path.write_text(CONFIG.format(watchdog=watchdog, send_async=send_async))
    generate_main(path)
    defines = {d.name: str(d.value) for d in CORE.defines}
    assert defines.get("USE_MQTT_SYNC_NETWORK_TIMEOUT_MS") == timeout
    assert defines.get("USE_MQTT_SYNC_CALL_WDT_TIMEOUT_MS") == wdt_scope

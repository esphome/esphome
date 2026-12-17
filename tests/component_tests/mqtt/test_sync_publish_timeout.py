"""Tests for the network timeout and task watchdog of the synchronous ESP32 publish."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE

CONFIG = """\
esphome:
  name: test
{loop}
esp32:
  board: esp32dev
  framework:
    type: esp-idf
{sdkconfig}  watchdog_timeout: {watchdog}

wifi:
  ssid: test
  password: testtest

mqtt:
  broker: 192.168.1.2
  idf_send_async: {send_async}
"""


@pytest.mark.parametrize(
    ("watchdog", "sdkconfig_wdt", "loop", "send_async", "timeout", "wdt_s", "warns"),
    [
        # One stalled call is 17 s; with the 16 ms loop it can start a feed interval late
        ("5s", None, None, "false", "5000", 22, False),
        ("30s", None, None, "false", "5000", 30, False),
        # A long loop interval sleeps up to two more feed intervals before the next feed
        ("5s", None, "20s", "false", "5000", 43, False),
        ("30s", None, "20s", "false", "5000", 43, False),
        ("0s", None, None, "false", "5000", None, False),
        ("5s", None, None, "true", None, 5, False),
        # A timeout set through sdkconfig_options is kept, with a warning
        ("5s", "10", None, "false", "5000", "10", True),
    ],
)
def test_sync_publish_task_wdt(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    watchdog: str,
    sdkconfig_wdt: str | None,
    loop: str | None,
    send_async: str,
    timeout: str | None,
    wdt_s: int | str | None,
    warns: bool,
) -> None:
    """Sync MQTT raises the task watchdog once at build time; async leaves it alone."""
    sdkconfig = (
        f"    sdkconfig_options:\n      CONFIG_ESP_TASK_WDT_TIMEOUT_S: '{sdkconfig_wdt}'\n"
        if sdkconfig_wdt
        else ""
    )
    path = tmp_path / "test.yaml"
    path.write_text(
        CONFIG.format(
            loop=f"  loop_interval: {loop}\n" if loop else "",
            sdkconfig=sdkconfig,
            watchdog=watchdog,
            send_async=send_async,
        )
    )
    generate_main(path)
    defines = {d.name: str(d.value) for d in CORE.defines}
    assert defines.get("USE_MQTT_SYNC_NETWORK_TIMEOUT_MS") == timeout
    wdt = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS].get(
        "CONFIG_ESP_TASK_WDT_TIMEOUT_S"
    )
    # A user's sdkconfig value is kept as written
    assert getattr(wdt, "value", wdt) == wdt_s
    assert ("can reset the device" in caplog.text) is warns

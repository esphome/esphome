"""Tests for the task watchdog of the synchronous ESP32 publish."""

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
    ("watchdog", "sdkconfig_wdt", "loop", "send_async", "wdt_s", "warns"),
    [
        # One stalled call is 32 s; with the 16 ms loop it can start a feed interval late
        ("5s", None, None, "false", 41, False),
        ("30s", None, None, "false", 41, False),
        ("50s", None, None, "false", 50, False),
        # A long loop interval sleeps up to two more feed intervals before the next feed
        ("5s", None, "10s", "false", 53, False),
        # Past 16 s even the 60 s maximum is too short
        ("5s", None, "20s", "false", 60, True),
        ("0s", None, None, "false", None, False),
        ("5s", None, None, "true", 5, False),
        # A timeout set through sdkconfig_options is kept, with a warning
        ("5s", "10", None, "false", "10", True),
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
    wdt = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS].get(
        "CONFIG_ESP_TASK_WDT_TIMEOUT_S"
    )
    # A user's sdkconfig value is kept as written
    assert getattr(wdt, "value", wdt) == wdt_s
    assert ("can reset the device" in caplog.text) is warns
    assert ("loop_interval to 16s or less" in caplog.text) is (loop == "20s")

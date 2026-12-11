"""Tests for what the synchronous ESP32 publish needs."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE

CONFIG = """\
esphome:
  name: test

esp32:
  board: esp32dev
  framework:
    type: {framework}
    version: {version}

wifi:
  ssid: test
  password: testtest

mqtt:
  broker: 192.168.1.2
{extra}"""


@pytest.mark.parametrize(
    ("framework", "version", "extra", "error"),
    [
        ("esp-idf", "5.5.0", "", "got ESP-IDF 5.5.0"),
        ("esp-idf", "5.5.1", "", None),
        ("esp-idf", "5.4.3", "  idf_send_async: true\n", None),
        ("arduino", "3.3.0", "", "got ESP-IDF 5.5.0"),
        ("arduino", "3.3.1", "", None),
        ("arduino", "3.3.0", "  idf_send_async: true\n", None),
    ],
)
def test_sync_publish_version_cutoff(
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
    framework: str,
    version: str,
    extra: str,
    error: str | None,
) -> None:
    """The synchronous publish needs ESP-IDF 5.5.1, which Arduino 3.3.1 is the first to use."""
    path = tmp_path / "test.yaml"
    path.write_text(CONFIG.format(framework=framework, version=version, extra=extra))
    CORE.config_path = path

    assert (read_config({}) is None) is (error is not None)
    out = capsys.readouterr().out
    if error is not None:
        assert "MQTT needs ESP-IDF 5.5.1 or later (Arduino 3.3.1 or later)" in out
        assert error in out


@pytest.mark.parametrize("send_async", [False, True])
def test_sync_publish_lwip_tcp(
    component_config_path: Callable[[str], Path],
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
    send_async: bool,
) -> None:
    """The socket check uses the fast select helpers, which lwip_tcp leaves out."""
    config = component_config_path("sync_lwip_tcp.yaml").read_text()
    if send_async:
        config += "  idf_send_async: true\n"
    path = tmp_path / "test.yaml"
    path.write_text(config)
    CORE.config_path = path

    assert (read_config({}) is None) is not send_async
    out = capsys.readouterr().out
    assert ("MQTT on ESP32 needs socket implementation" in out) is not send_async

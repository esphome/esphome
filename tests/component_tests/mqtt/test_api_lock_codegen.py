"""Tests for when the ESP32 publish takes esp-mqtt's client lock without waiting."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32.const import KEY_ESP32, KEY_SRC_CMAKE
from esphome.components.mqtt import _api_lock_headers_cmake
from esphome.core import CORE


@pytest.mark.parametrize(
    ("framework", "extra", "windows", "component"),
    [
        pytest.param(
            "{type: esp-idf, version: 6.1.1}", "", False, "espressif__mqtt", id="idf_6"
        ),
        pytest.param(
            "{type: esp-idf, version: 5.5.6}", "", False, "mqtt", id="idf_5_5"
        ),
        pytest.param(
            "{type: arduino, version: 3.3.12}", "", False, "mqtt", id="arduino"
        ),
        pytest.param(
            "{type: esp-idf, version: 6.1.1}",
            "  idf_send_async: true\n",
            False,
            None,
            id="async",
        ),
        pytest.param("{type: esp-idf, version: 6.1.1}", "", True, None, id="windows"),
        # PlatformIO builds cannot reach the private headers
        pytest.param(
            "{type: esp-idf, version: 6.1.1}\n  toolchain: platformio",
            "",
            False,
            None,
            id="platformio",
        ),
    ],
)
def test_api_lock_only_on_native_sync_builds(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    framework: str,
    extra: str,
    windows: bool,
    component: str | None,
) -> None:
    """The helper is built against the esp-mqtt component the build uses, or not at all."""
    monkeypatch.setattr("esphome.components.mqtt.IS_WINDOWS", windows)
    config = tmp_path / "test.yaml"
    config.write_text(
        "esphome:\n  name: test\n\nesp32:\n  variant: esp32\n"
        f"  framework: {framework}\n\nwifi:\n  ssid: test\n  password: testtest\n\n"
        f"mqtt:\n  broker: 192.168.1.2\n{extra}"
    )
    generate_main(config)
    defines = {define.name for define in CORE.defines}
    assert ("USE_MQTT_IDF_API_LOCK" in defines) is (component is not None)
    src_cmake = CORE.data[KEY_ESP32][KEY_SRC_CMAKE]
    for name in ("espressif__mqtt", "mqtt"):
        assert (_api_lock_headers_cmake(name) in src_cmake) is (name == component)

"""Tests for the Bluedroid wraps that keep BTA DM registered until the radio is off."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32.const import KEY_ESP32, KEY_SRC_CMAKE
from esphome.components.esp32_ble import bluedroid_headers_cmake
from esphome.core import CORE

_WRAPPED = ("bta_sys_hw_register", "bta_dm_sm_disable")
_WRAP_FLAGS = {f"-Wl,--wrap={s}" for s in _WRAPPED} | {
    f"-Wl,--undefined=__wrap_{s}" for s in _WRAPPED
}


@pytest.mark.parametrize(
    ("framework", "expected"),
    [
        pytest.param("{type: esp-idf, version: 5.5.6}", True, id="idf_5_5_6"),
        pytest.param("{type: esp-idf, version: 6.0.1}", True, id="idf_6"),
        pytest.param("{type: arduino, version: 3.3.12}", True, id="arduino"),
        # PlatformIO builds cannot reach the private headers
        pytest.param(
            "{type: esp-idf, version: 5.5.6}\n  toolchain: platformio",
            False,
            id="platformio",
        ),
    ],
)
def test_wraps_on_native_builds(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    framework: str,
    expected: bool,
) -> None:
    config = tmp_path / "test.yaml"
    config.write_text(
        "esphome:\n  name: test\n\nesp32:\n  variant: esp32\n"
        f"  framework: {framework}\n\nesp32_ble: {{}}\n"
    )
    generate_main(config)
    assert CORE.build_flags & _WRAP_FLAGS == (_WRAP_FLAGS if expected else set())
    defines = {define.name for define in CORE.defines}
    assert ("USE_ESP32_BLE_BLUEDROID_DM_DISABLE" in defines) is expected
    headers = bluedroid_headers_cmake("bluedroid_dm_disable.c")
    assert (headers in CORE.data[KEY_ESP32][KEY_SRC_CMAKE]) is expected

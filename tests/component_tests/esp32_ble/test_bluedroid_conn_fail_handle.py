"""Tests for the wrap that stops a failed LE connection ending a live link."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE
from tests.component_tests.esp32_ble.test_bluedroid_gattc_order import _CLIENTS

_WRAP_FLAGS = {
    "-Wl,--wrap=btm_ble_conn_complete",
    "-Wl,--undefined=__wrap_btm_ble_conn_complete",
}


@pytest.mark.parametrize(
    ("framework", "client", "expected"),
    [
        pytest.param(
            "{type: esp-idf, version: 5.5.6}", "bluetooth_proxy", True, id="proxy"
        ),
        pytest.param(
            "{type: esp-idf, version: 5.5.5}", "ble_client", True, id="idf_5_5_5"
        ),
        pytest.param("{type: esp-idf, version: 5.5.6}", "none", False, id="no_client"),
        pytest.param(
            "{type: esp-idf, version: 5.5.6}\n  toolchain: platformio",
            "ble_client",
            True,
            id="platformio",
        ),
    ],
)
def test_wrap_only_with_a_gatt_client(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    framework: str,
    client: str,
    expected: bool,
) -> None:
    config = tmp_path / "test.yaml"
    config.write_text(
        "esphome:\n  name: test\n\nesp32:\n  variant: esp32\n"
        f"  framework: {framework}\n\nesp32_ble: {{}}\n\n" + _CLIENTS[client]
    )
    generate_main(config)
    assert CORE.build_flags & _WRAP_FLAGS == (_WRAP_FLAGS if expected else set())
    defines = {define.name for define in CORE.defines}
    assert ("USE_ESP32_BLE_BLUEDROID_CONN_FAIL_HANDLE" in defines) is expected

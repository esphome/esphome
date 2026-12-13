"""Tests for the Bluedroid task stacks on picolibc builds."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE


@pytest.mark.parametrize(
    ("framework", "btc", "btu", "trimmed"),
    [
        pytest.param(
            "{type: esp-idf, version: 6.1.1}", 2560, 7680, True, id="picolibc"
        ),
        pytest.param(
            "{type: esp-idf, version: 6.1.1, sdkconfig_options: {CONFIG_LIBC_NEWLIB: y}}",
            None,
            8192,
            False,
            id="newlib",
        ),
        pytest.param("{type: esp-idf, version: 5.5.5}", None, 8192, False, id="idf5"),
        pytest.param(
            "{type: esp-idf, version: 6.1.1,"
            ' sdkconfig_options: {CONFIG_BT_BTU_TASK_STACK_SIZE: "10240"}}',
            2560,
            "10240",
            True,
            id="btu_user_override",
        ),
    ],
)
def test_bluedroid_task_stacks(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    framework: str,
    btc: int | None,
    btu: int | str,
    trimmed: bool,
) -> None:
    """Only picolibc builds drop the newlib allowance, whatever order the components run in."""
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: esp32\n"
        f"  framework: {framework}\n\nesp32_ble_tracker: {{}}\n"
    )
    generate_main(config)
    options = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert options.get("CONFIG_BT_BTC_TASK_STACK_SIZE") == btc
    btu_value = options["CONFIG_BT_BTU_TASK_STACK_SIZE"]
    assert getattr(btu_value, "value", btu_value) == btu
    defines = {define.name for define in CORE.defines}
    assert ("USE_ESP32_PICOLIBC_STACK_TRIM" in defines) is trimmed

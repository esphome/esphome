"""Tests for the Bluedroid task stacks on picolibc builds."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32 import RawSdkconfigValue
from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE

PICOLIBC = "{type: esp-idf, version: 6.1.1}"
NEWLIB = "{type: esp-idf, version: 6.1.1, sdkconfig_options: {CONFIG_LIBC_NEWLIB: y}}"


@pytest.mark.parametrize(
    ("variant", "framework", "btc", "btu"),
    [
        pytest.param("esp32", PICOLIBC, 2560, 7680, id="picolibc"),
        pytest.param("esp32", NEWLIB, None, 8192, id="newlib"),
        pytest.param("esp32", "{type: esp-idf, version: 5.5.5}", None, 8192, id="idf5"),
        pytest.param(
            "esp32",
            "{type: esp-idf, version: 6.1.1,"
            ' sdkconfig_options: {CONFIG_BT_BTU_TASK_STACK_SIZE: "10240"}}',
            2560,
            RawSdkconfigValue("10240"),
            id="btu_user_override",
        ),
        pytest.param("esp32s3", PICOLIBC, 2560, 7680, id="xtensa_s3"),
        # RISC-V: 2,816 B BTC and 4,864 B BTU in total, IDF adds the 512 B allowance
        pytest.param("esp32c3", PICOLIBC, 2304, 4352, id="riscv_c3"),
        pytest.param("esp32c3", NEWLIB, None, 8192, id="riscv_newlib"),
    ],
)
def test_bluedroid_task_stacks(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    variant: str,
    framework: str,
    btc: int | None,
    btu: int | RawSdkconfigValue,
) -> None:
    """Only picolibc builds drop the newlib allowance, whatever order the components run in."""
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: {variant}\n"
        f"  framework: {framework}\n\nesp32_ble_tracker: {{}}\n"
    )
    generate_main(config)
    options = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert options.get("CONFIG_BT_BTC_TASK_STACK_SIZE") == btc
    assert options["CONFIG_BT_BTU_TASK_STACK_SIZE"] == btu
    defines = {define.name for define in CORE.defines}
    assert ("USE_ESP32_PICOLIBC_STACK_TRIM" in defines) is (btc is not None)


def test_riscv_stacks_without_trim(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """The RISC-V sizes still apply once IDF drops its picolibc allowance."""
    monkeypatch.setattr(
        "esphome.components.esp32_ble.picolibc_task_stack_trim", lambda: 0
    )
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: esp32c3\n"
        f"  framework: {PICOLIBC}\n\nesp32_ble_tracker: {{}}\n"
    )
    generate_main(config)
    options = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert options["CONFIG_BT_BTC_TASK_STACK_SIZE"] == 2816
    assert options["CONFIG_BT_BTU_TASK_STACK_SIZE"] == 4864

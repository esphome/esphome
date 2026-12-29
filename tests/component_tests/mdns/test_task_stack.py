"""The mDNS task stack is lowered only on picolibc builds, further on RISC-V."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32 import RawSdkconfigValue
from tests.component_tests.network import sdkconfig_option

PICOLIBC = "{type: esp-idf, version: 6.1.1}"
NEWLIB = "{type: esp-idf, version: 6.1.1, sdkconfig_options: {CONFIG_LIBC_NEWLIB: y}}"
IDF5 = "{type: esp-idf, version: 5.5.5}"
NOT_OPTIMIZED = (
    "{type: esp-idf, version: 6.1.1, advanced: {compiler_optimization: NONE}}"
)
USER_SIZE = (
    "{type: esp-idf, version: 6.1.1,"
    ' sdkconfig_options: {CONFIG_MDNS_TASK_STACK_SIZE: "6144"}}'
)


@pytest.mark.parametrize(
    ("variant", "framework", "size"),
    [
        pytest.param("esp32", PICOLIBC, 3584, id="xtensa"),
        pytest.param("esp32c3", PICOLIBC, 3072, id="riscv"),
        pytest.param("esp32c3", NOT_OPTIMIZED, 3584, id="riscv_not_optimized"),
        pytest.param("esp32c3", NEWLIB, None, id="riscv_newlib"),
        pytest.param("esp32c3", IDF5, None, id="riscv_idf5"),
        pytest.param(
            "esp32", USER_SIZE, RawSdkconfigValue("6144"), id="xtensa_user_size_kept"
        ),
        pytest.param(
            "esp32c3", USER_SIZE, RawSdkconfigValue("6144"), id="riscv_user_size_kept"
        ),
    ],
)
def test_mdns_task_stack(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    variant: str,
    framework: str,
    size: int | RawSdkconfigValue | None,
) -> None:
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: {variant}\n  framework: {framework}\n\n"
        'wifi:\n  ssid: "test_ssid"\n  password: "test_password"\n'
    )
    generate_main(config)
    assert sdkconfig_option("CONFIG_MDNS_TASK_STACK_SIZE") == size

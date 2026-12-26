"""The mDNS task stack drops newlib's printf allowance only on picolibc builds."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32 import RawSdkconfigValue
from tests.component_tests.network import sdkconfig_option


@pytest.mark.parametrize(
    ("framework", "size"),
    [
        pytest.param("{type: esp-idf, version: 6.1.1}", 3584, id="picolibc"),
        pytest.param(
            "{type: esp-idf, version: 6.1.1, sdkconfig_options: {CONFIG_LIBC_NEWLIB: y}}",
            None,
            id="newlib",
        ),
        pytest.param("{type: esp-idf, version: 5.5.5}", None, id="idf5"),
        pytest.param(
            "{type: esp-idf, version: 6.1.1,"
            ' sdkconfig_options: {CONFIG_MDNS_TASK_STACK_SIZE: "6144"}}',
            RawSdkconfigValue("6144"),
            id="user_size_kept",
        ),
    ],
)
def test_mdns_task_stack(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    framework: str,
    size: int | RawSdkconfigValue | None,
) -> None:
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  board: esp32dev\n  framework: {framework}\n\n"
        'wifi:\n  ssid: "test_ssid"\n  password: "test_password"\n'
    )
    generate_main(config)
    assert sdkconfig_option("CONFIG_MDNS_TASK_STACK_SIZE") == size

"""Tests for the esp32_camera autofocus option and trigger_focus action."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.components.esp32_camera import AF_DEFAULT_TIMEOUT_MS
from esphome.core import CORE
from tests.component_tests.helpers import get_define_value

from .test_capture_delay import BASE

NAME = "  name: test\n"
TRIGGER = "  on_boot:\n    - esp32_camera.trigger_focus: cam\n"


@pytest.mark.parametrize(
    ("options", "trigger", "timeout", "continuous"),
    [
        ("", True, AF_DEFAULT_TIMEOUT_MS, False),
        ("  autofocus: {}\n", False, AF_DEFAULT_TIMEOUT_MS, True),
        ("  autofocus:\n    mode: MANUAL\n    timeout: 1s\n", True, 1000, False),
    ],
)
def test_autofocus_codegen(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    options: str,
    trigger: bool,
    timeout: int,
    continuous: bool,
) -> None:
    path = tmp_path / "test.yaml"
    base = BASE.replace(NAME, NAME + TRIGGER) if trigger else BASE
    path.write_text(base + options)
    main_cpp = generate_main(path)

    defines = {d.name for d in CORE.defines}
    assert "USE_ESP32_CAMERA_AUTOFOCUS" in defines
    assert get_define_value("ESP32_CAMERA_AF_TIMEOUT_MS") == str(timeout)
    assert ("USE_ESP32_CAMERA_AUTOFOCUS_CONTINUOUS" in defines) == continuous
    assert CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]["CONFIG_CAMERA_AF_SUPPORT"]
    assert main_cpp.count("trigger_focus()") == int(trigger)


def test_no_autofocus_without_option_or_action(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(BASE)
    generate_main(path)

    assert "USE_ESP32_CAMERA_AUTOFOCUS" not in {d.name for d in CORE.defines}
    assert "CONFIG_CAMERA_AF_SUPPORT" not in CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]

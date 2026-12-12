"""Code generation picks Bosch's legacy or standard config file from the features each sensor uses."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE

LEGACY = "bmi270::BMI270Component(&bmi270::BMI270_LEGACY_VARIANT)"
STANDARD = "bmi270::BMI270Component(&bmi270::BMI270_STANDARD_VARIANT)"


@pytest.mark.parametrize(
    ("config_file", "expected", "other"),
    [
        ("tap_sensor.yaml", LEGACY, STANDARD),
        ("tap_option.yaml", LEGACY, STANDARD),
        ("legacy_interrupt.yaml", LEGACY, STANDARD),
        ("wrist_interrupt.yaml", STANDARD, LEGACY),
        ("plain.yaml", STANDARD, LEGACY),
        ("hub_function.yaml", STANDARD, LEGACY),
    ],
)
def test_config_file_choice(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    expected: str,
    other: str,
) -> None:
    main_cpp = generate_main(component_config_path(config_file))
    assert expected in main_cpp
    assert other not in main_cpp


def test_mixed_build_has_both_files(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("mixed.yaml"))
    assert f"new(tap_imu) {LEGACY}" in main_cpp
    assert f"new(wrist_imu) {STANDARD}" in main_cpp
    # Triple tap only, default tap settings; every legacy interrupt on pin 1
    assert "tap_imu->set_tap(4, 9, 130, 80, 0, 2);" in main_cpp
    assert "tap_imu->set_interrupt_map(255, 0);" in main_cpp
    # No motion: 100 ms in 20 ms steps on all axes, 70 mg, output on bit 5
    assert "wrist_imu->set_no_motion(57349, 45199);" in main_cpp
    assert "wrist_imu->set_interrupt_map(119, 8);" in main_cpp


def test_tap_and_wrist_on_one_sensor_is_rejected(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
) -> None:
    CORE.config_path = component_config_path("tap_and_wrist.yaml")
    assert read_config({}) is None
    assert (
        "double_tap need Bosch's legacy config file and wrist_gesture need the standard one"
        in capsys.readouterr().out
    )

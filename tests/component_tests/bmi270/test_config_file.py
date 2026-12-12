"""Code generation picks Bosch's legacy or standard config file from the features each sensor uses."""

from collections.abc import Callable
from pathlib import Path

import pytest

LEGACY = "bmi270::BMI270Component(&bmi270::BMI270_LEGACY_VARIANT)"
STANDARD = "bmi270::BMI270Component(&bmi270::BMI270_STANDARD_VARIANT)"


@pytest.mark.parametrize(
    ("config_file", "expected", "other"),
    [
        ("tap_sensor.yaml", LEGACY, STANDARD),
        ("tap_option.yaml", LEGACY, STANDARD),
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
    assert f"new(still_imu) {STANDARD}" in main_cpp
    # Triple tap only, default tap settings; every interrupt on pin 1
    assert "tap_imu->set_tap(4, 9, 130, 80, 0, 2);" in main_cpp
    assert "tap_imu->set_interrupt_map(105, 0);" in main_cpp
    # No motion: 100 ms in 20 ms steps on all axes, 70 mg, output on bit 5
    assert "still_imu->set_no_motion(57349, 45199);" in main_cpp
    assert "still_imu->set_interrupt_map(65, 32);" in main_cpp

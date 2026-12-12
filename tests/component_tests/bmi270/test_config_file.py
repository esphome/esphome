"""Code generation of the bmi270 config file choice, motion features and interrupt map."""

from collections.abc import Callable
from pathlib import Path

import pytest

STANDARD = "bmi270::BMI270Component(&bmi270::BMI270_STANDARD_VARIANT)"


@pytest.mark.parametrize("config_file", ["plain.yaml", "hub_function.yaml"])
def test_standard_config_file(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
) -> None:
    main_cpp = generate_main(component_config_path(config_file))
    assert STANDARD in main_cpp
    assert "BMI270_LEGACY_VARIANT" not in main_cpp


def test_motion_feature_and_interrupt_map(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("mixed.yaml"))
    # No motion: 100 ms in 20 ms steps on all axes, 70 mg, output on bit 5
    assert "still_imu->set_no_motion(57349, 45199);" in main_cpp
    assert "still_imu->set_interrupt_map(65, 32);" in main_cpp
    assert "idle_imu->set_no_motion(" not in main_cpp


def test_pin_blocks(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("pins.yaml"))
    # pin1: active high, open drain, output; pin2: output and input
    assert "imu->set_int_io_ctrl(14, 24);" in main_cpp

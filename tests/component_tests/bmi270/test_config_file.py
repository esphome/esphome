"""Code generation of the bmi270 config file, motion features, interrupt map and pins."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE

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


def test_motion_features_and_interrupt_map(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("motion.yaml"))
    # Any motion: 200 ms in 20 ms steps on all axes, 0.1 g, output on bit 6
    assert "imu->set_any_motion(57354, 47309);" in main_cpp
    # Significant motion: Bosch's 5 s block, output on bit 0
    assert "imu->set_significant_motion(250, 3);" in main_cpp
    assert "set_no_motion(" not in main_cpp
    # Significant motion on both pins; any motion, not listed, on pin 1
    assert "imu->set_interrupt_map(65, 1);" in main_cpp


def test_only_used_features_are_mapped(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("mixed.yaml"))
    # No motion: 100 ms in 20 ms steps on all axes, 70 mg, output on bit 5
    assert "still_imu->set_no_motion(57349, 45199);" in main_cpp
    assert "still_imu->set_interrupt_map(0, 32);" in main_cpp
    assert "idle_imu->set_interrupt_map(0, 0);" in main_cpp


def test_pin_blocks(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("pins.yaml"))
    # pin1: active high, open drain, output; pin2: output and input
    assert "imu->set_int_io_ctrl(14, 24);" in main_cpp


@pytest.mark.parametrize(
    ("config_file", "message"),
    [
        (
            "two_any_motion.yaml",
            "Only one 'any_motion' binary sensor can use this bmi270",
        ),
        (
            "interrupt_without_sensor.yaml",
            "The 'no_motion' interrupt needs a 'no_motion' binary sensor on this bmi270",
        ),
    ],
)
def test_rejected(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
    config_file: str,
    message: str,
) -> None:
    CORE.config_path = component_config_path(config_file)
    assert read_config({}) is None
    assert message in capsys.readouterr().out

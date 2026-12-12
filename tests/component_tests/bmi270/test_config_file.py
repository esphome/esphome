"""Code generation of the bmi270 settings: motion features, interrupt map, pins and power."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE


def _settings(
    hub: str,
    features: str = "{0x0000, 0x0000}, {0x0000, 0x0000}, {0x0000, 0x0000}",
    int_map: str = "{0x00, 0x00}",
    io_ctrl: str = "{0x00, 0x00}",
    pwr_conf: str = "0x02",
) -> str:
    return (
        f"static constexpr bmi270::BMI270Settings {hub}_settings PROGMEM = {{\n"
        "    .variant = &bmi270::BMI270_STANDARD_VARIANT,\n"
        f"    .feature_words = {{{features}}},\n"
        f"    .int_map = {int_map},\n"
        f"    .io_ctrl = {io_ctrl},\n"
        f"    .pwr_conf = {pwr_conf},\n"
        "};"
    )


def test_settings_passed_to_constructor(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("hub_function.yaml"))
    assert "bmi270::BMI270Component(&imu_settings)" in main_cpp
    assert "bmi270::BMI270Component(&idle_imu_settings)" in main_cpp
    # Nothing on, FIFO self wakeup as before
    assert _settings("idle_imu") in main_cpp


def test_motion_features_and_interrupt_map(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("motion.yaml"))
    # Any motion: 200 ms in 20 ms steps on all axes, 0.1 g, output on bit 6.
    # Significant motion: Bosch's 5 s block, output on bit 0, on both pins;
    # any motion, not listed, goes to pin 1
    assert (
        _settings(
            "imu",
            features="{0xe00a, 0xb8cd}, {0x0000, 0x0000}, {0x00fa, 0x0003}",
            int_map="{0x41, 0x01}",
        )
        in main_cpp
    )


def test_only_used_features_are_mapped(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("mixed.yaml"))
    # No motion: 100 ms in 20 ms steps on all axes, 70 mg, output on bit 5, on pin 2 only
    assert (
        _settings(
            "still_imu",
            features="{0x0000, 0x0000}, {0xe005, 0xb08f}, {0x0000, 0x0000}",
            int_map="{0x00, 0x20}",
        )
        in main_cpp
    )
    assert _settings("idle_imu") in main_cpp


def test_pins_and_power(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("pins.yaml"))
    # pin1: active high, open drain, output; pin2: output and input;
    # advanced power save on, FIFO self wakeup off
    assert _settings("imu", io_ctrl="{0x0e, 0x18}", pwr_conf="0x01") in main_cpp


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

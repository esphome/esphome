"""Code generation of the bmi270 settings: motion features, pins and power."""

from collections.abc import Callable, Sequence
from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE, HexInt


def _hex(values: Sequence[int]) -> str:
    return "{" + ", ".join(str(HexInt(v)) for v in values) + "}"


def _settings(
    hub: str,
    features: Sequence[tuple[int, int]] = ((0, 0), (0, 0), (0, 0)),
    int_map: tuple[int, int] = (0, 0),
    io_ctrl: tuple[int, int] = (0, 0),
    pwr_conf: int = 0x02,
) -> str:
    """The settings array code generation emits for a hub."""
    return (
        f"static constexpr bmi270::BMI270Settings {hub}_settings[] PROGMEM = "
        "{bmi270::BMI270Settings{\n"
        "  .variant = (&bmi270::BMI270_STANDARD_VARIANT),\n"
        f"  .feature_words = {{{', '.join(_hex(w) for w in features)}}},\n"
        f"  .int_map = {_hex(int_map)},\n"
        f"  .io_ctrl = {_hex(io_ctrl)},\n"
        f"  .pwr_conf = {HexInt(pwr_conf)},\n"
        "}};"
    )


def test_settings_passed_to_constructor(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("hub_function.yaml"))
    assert "bmi270::BMI270Component(imu_settings)" in main_cpp
    assert "bmi270::BMI270Component(idle_imu_settings)" in main_cpp
    # Nothing on, FIFO self wakeup as before
    assert _settings("idle_imu") in main_cpp


def test_motion_features_and_interrupt_map(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("motion.yaml"))
    # Any motion: 200 ms in 20 ms steps on all axes, 0.1 g, output on bit 6.
    # Significant motion: Bosch's 5 s block, output on bit 0, on pin 1;
    # any motion, not listed, goes to pin 2, whose output is off
    assert (
        _settings(
            "imu",
            features=((0xE00A, 0xB8CD), (0x0000, 0x0000), (0x00FA, 0x0003)),
            int_map=(0x01, 0x40),
            io_ctrl=(0x08, 0x00),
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
            features=((0x0000, 0x0000), (0xE005, 0xB08F), (0x0000, 0x0000)),
            int_map=(0x00, 0x20),
            io_ctrl=(0x00, 0x08),
        )
        in main_cpp
    )
    # Any motion: 100 ms on all axes, 83 mg, output on bit 6; not listed, so it goes to
    # pin 2, whose output is off
    assert (
        _settings(
            "moving_imu",
            features=((0xE005, 0xB8AA), (0x0000, 0x0000), (0x0000, 0x0000)),
            int_map=(0x00, 0x40),
        )
        in main_cpp
    )


def test_unlisted_feature_avoids_an_output_pin(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("unlisted_pin2_output.yaml"))
    # pin2 drives its output, so the unlisted any motion goes to pin 1
    assert "  .int_map = {0x40, 0x00},\n" in main_cpp


def test_pins_and_power(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("pins.yaml"))
    # pin1: active high, open drain, output; pin2: output and input;
    # advanced power save on, FIFO self wakeup off
    assert _settings("imu", io_ctrl=(0x0E, 0x18), pwr_conf=0x01) in main_cpp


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
        ("interrupt_no_pins.yaml", "length of value must be at least 1"),
        (
            "interrupt_pin_output_off.yaml",
            (
                "The 'any_motion' interrupt needs 'pin1: output_enabled: true' to drive "
                "the pin; leave it out of 'interrupts' if only the binary sensor needs it"
            ),
        ),
        (
            "unlisted_both_outputs.yaml",
            (
                "With both pin outputs on, list any_motion under 'interrupts', "
                "so the chip can report them"
            ),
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

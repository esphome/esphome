"""Code generation of the bmi270 settings: config file, motion features, taps, pins and power."""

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
    taps: Sequence[int] | None = None,
) -> str:
    """The settings array code generation emits for a hub."""
    variant = "STANDARD" if taps is None else "LEGACY"
    tap_line = "" if taps is None else f"  .tap_words = {_hex(taps)},\n"
    return (
        f"static constexpr bmi270::BMI270Settings {hub}_settings[] PROGMEM = "
        "{bmi270::BMI270Settings{\n"
        f"  .variant = (&bmi270::BMI270_{variant}_VARIANT),\n"
        f"  .feature_words = {{{', '.join(_hex(w) for w in features)}}},\n"
        f"{tap_line}"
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
    # Triple tap with the default tap settings loads the legacy file
    assert (
        _settings(
            "tap_imu",
            int_map=(0x00, 0x08),
            taps=(0x0044, 0x0009, 0x0082, 0x0050, 0x0000, 0x0002),
        )
        in main_cpp
    )


def test_tap_sensors_use_the_defaults(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("tap_sensors.yaml"))
    # Single and double tap on the z axis at 9 steps of 78.125 mg, 650 ms and 400 ms
    assert (
        _settings(
            "imu",
            int_map=(0x00, 0x08),
            taps=(0x0043, 0x0009, 0x0082, 0x0050, 0x0000, 0x0002),
        )
        in main_cpp
    )
    assert "set_tap_threshold" not in main_cpp


def test_unlisted_feature_avoids_an_output_pin(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("unlisted_pin2_output.yaml"))
    # pin2 drives its output, so the unlisted any motion goes to pin 1
    assert "  .int_map = {0x40, 0x00},\n" in main_cpp


def test_tap_block(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("tap_block.yaml"))
    # on_tap and on_triple_tap: 1 g is 13 steps, 500 ms and 300 ms in 5 ms steps,
    # debounce on, x axis; the tap interrupt on pin 2 only
    assert (
        _settings(
            "imu",
            int_map=(0x00, 0x08),
            io_ctrl=(0x00, 0x08),
            taps=(0x0045, 0x000D, 0x0064, 0x003C, 0x0001, 0x0000),
        )
        in main_cpp
    )
    assert "imu->set_tap_threshold(1.0f);" in main_cpp
    assert "imu->add_on_triple_tap_callback(" in main_cpp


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
        ("tap_two_axes.yaml", "The BMI270 detects taps on one axis"),
        ("tap_threshold_too_high.yaml", "Can be at most 1.17188g"),
        (
            "tap_block_unused.yaml",
            (
                "The tap block needs 'on_tap', 'on_double_tap' or 'on_triple_tap', "
                "or a tap binary sensor on this bmi270"
            ),
        ),
        (
            "tap_interrupt_without_taps.yaml",
            (
                "The 'tap' interrupt needs a tap block trigger or a tap binary sensor "
                "on this bmi270"
            ),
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
        (
            "two_single_tap.yaml",
            "Only one 'single_tap' binary sensor can use this bmi270",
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

"""Code generation of the bmi270 settings: config file, motion features, taps, pins and power."""

from collections.abc import Callable, Sequence
from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE, HexInt


def _hex(values: Sequence[int]) -> str:
    return "{" + ", ".join(str(HexInt(v)) for v in values) + "}"


def _rows(hub: str, rows: Sequence[tuple[int, int, int]]) -> str:
    """The feature row array code generation emits for a hub."""
    entries = ", ".join(
        "bmi270::BMI270FeatureRow{\n"
        f"  .page = {HexInt(page)},\n"
        f"  .reg = {HexInt(reg)},\n"
        f"  .word = {HexInt(word)},\n"
        "}"
        for page, reg, word in rows
    )
    return (
        f"static constexpr bmi270::BMI270FeatureRow {hub}_feature_rows[] PROGMEM = "
        f"{{{entries}}};"
    )


def _settings(
    hub: str,
    rows: Sequence[tuple[int, int, int]] = (),
    int_map: tuple[int, int] = (0, 0),
    io_ctrl: tuple[int, int] = (0, 0),
    pwr_conf: int = 0x02,
    legacy: bool = False,
    tap_axis: int | None = None,
) -> str:
    """The settings array code generation emits for a hub."""
    variant = "LEGACY" if legacy else "STANDARD"
    tap_line = "" if tap_axis is None else f"  .tap_axis = {tap_axis},\n"
    return (
        f"static constexpr bmi270::BMI270Settings {hub}_settings[] PROGMEM = "
        "{bmi270::BMI270Settings{\n"
        f"  .variant = (&bmi270::BMI270_{variant}_VARIANT),\n"
        f"  .feature_rows = {f'{hub}_feature_rows' if rows else 'nullptr'},\n"
        f"  .feature_row_count = {len(rows)},\n"
        f"  .int_map = {_hex(int_map)},\n"
        f"  .io_ctrl = {_hex(io_ctrl)},\n"
        f"  .pwr_conf = {HexInt(pwr_conf)},\n"
        f"{tap_line}"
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
    rows = (
        (0x01, 0x3C, 0xE00A),
        (0x01, 0x3E, 0xB8CD),
        (0x02, 0x34, 0x00FA),
        (0x02, 0x3E, 0x0003),
    )
    assert _rows("imu", rows) in main_cpp
    assert (
        _settings("imu", rows=rows, int_map=(0x01, 0x40), io_ctrl=(0x08, 0x00))
        in main_cpp
    )


def test_only_used_features_are_mapped(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("mixed.yaml"))
    # No motion: 100 ms in 20 ms steps on all axes, 70 mg, output on bit 5, on pin 2 only
    still_rows = ((0x02, 0x30, 0xE005), (0x02, 0x32, 0xB08F))
    assert _rows("still_imu", still_rows) in main_cpp
    assert (
        _settings(
            "still_imu", rows=still_rows, int_map=(0x00, 0x20), io_ctrl=(0x00, 0x08)
        )
        in main_cpp
    )
    # Any motion: 100 ms on all axes, 83 mg, output on bit 6; not listed, so it goes to
    # pin 2, whose output is off
    moving_rows = ((0x01, 0x3C, 0xE005), (0x01, 0x3E, 0xB8AA))
    assert _rows("moving_imu", moving_rows) in main_cpp
    assert _settings("moving_imu", rows=moving_rows, int_map=(0x00, 0x40)) in main_cpp


def test_tap_sensors_load_the_legacy_file(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("tap_sensors.yaml"))
    # The legacy file places any motion on page 1 and significant motion on page 3; any
    # motion watches the x axis only. Single and double tap with the tap block defaults:
    # 9 steps of 78.125 mg, 650 ms and 400 ms in 5 ms steps, no wait for the gesture end,
    # z axis. Nothing listed, so all go to pin 2.
    rows = (
        (0x01, 0x36, 0x2005),
        (0x01, 0x38, 0xB8AA),
        (0x03, 0x34, 0x00FA),
        (0x03, 0x3E, 0x0003),
        (0x05, 0x30, 0x0043),
        (0x05, 0x34, 0x0009),
        (0x05, 0x36, 0x0082),
        (0x05, 0x3E, 0x0050),
        (0x06, 0x30, 0x0000),
        (0x06, 0x34, 0x0002),
    )
    assert _rows("imu", rows) in main_cpp
    assert _settings("imu", rows=rows, int_map=(0x00, 0x49), legacy=True) in main_cpp
    assert "set_tap_threshold" not in main_cpp


def test_tap_block(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("tap_block.yaml"))
    # on_tap and on_triple_tap: 1 g is 13 steps, 500 ms and 300 ms in 5 ms steps,
    # wait for the gesture end, x axis; the tap interrupt on pin 2 only
    rows = (
        (0x05, 0x30, 0x0045),
        (0x05, 0x34, 0x000D),
        (0x05, 0x36, 0x0064),
        (0x05, 0x3E, 0x003C),
        (0x06, 0x30, 0x0001),
        (0x06, 0x34, 0x0000),
    )
    assert _rows("imu", rows) in main_cpp
    assert (
        _settings(
            "imu",
            rows=rows,
            int_map=(0x00, 0x08),
            io_ctrl=(0x00, 0x08),
            legacy=True,
            tap_axis=0,
        )
        in main_cpp
    )
    assert "imu->set_tap_threshold(1.0f);" in main_cpp
    assert "imu->add_on_triple_tap_callback(" in main_cpp


def test_tap_outside_recommended_range(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    caplog: pytest.LogCaptureFixture,
) -> None:
    main_cpp = generate_main(component_config_path("tap_outside_recommended.yaml"))
    # 2 g is 26 steps (0x1A), above the recommended 15 but within the 205-step limit
    assert "  .reg = 0x34,\n  .word = 0x1A,\n" in main_cpp
    assert (
        "threshold is outside Bosch's recommended range of 0g to 1.171875g"
        in caplog.text
    )
    assert (
        "max_gesture_duration is outside Bosch's recommended range of 250ms to 1000ms"
        in caplog.text
    )
    assert (
        "quiet_time_after_gesture is outside Bosch's recommended range of 250ms to 500ms"
        in caplog.text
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
        ("tap_two_axes.yaml", "The BMI270 detects taps on one axis"),
        ("tap_threshold_too_high.yaml", "Can be at most 16.0156g"),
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

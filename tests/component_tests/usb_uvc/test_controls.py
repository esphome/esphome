"""Tests for the picture controls of usb_uvc."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE


def test_entities_are_tied_to_their_control(
    generate_main: Callable[[str], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/usb_uvc/usb_uvc_controls.yaml")

    assert "set_control_number(usb_uvc::CONTROL_BRIGHTNESS, " in main_cpp
    assert "set_control(usb_uvc::CONTROL_BRIGHTNESS, value)" in main_cpp
    assert "set_control_switch(usb_uvc::CONTROL_AUTO_EXPOSURE, " in main_cpp
    assert "set_control(usb_uvc::CONTROL_AUTO_EXPOSURE, state)" in main_cpp
    assert "set_control(usb_uvc::CONTROL_POWER_LINE_FREQUENCY, index)" in main_cpp


BASE = """esphome:
  name: test

esp32:
  variant: esp32p4
  framework:
    type: esp-idf

psram:

usb_uvc:
  name: Camera
"""


@pytest.mark.parametrize(
    ("domain", "first", "second"),
    [
        ("number", "brightness", "contrast"),
        ("switch", "auto_exposure", "auto_focus"),
        ("select", "power_line_frequency", "power_line_frequency"),
    ],
)
def test_one_platform_block_per_camera(
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
    domain: str,
    first: str,
    second: str,
) -> None:
    blocks = "".join(
        f"  - platform: usb_uvc\n    {key}:\n      name: {key} {i}\n"
        for i, key in enumerate((first, second))
    )
    CORE.config_path = tmp_path / "test.yaml"
    CORE.config_path.write_text(f"{BASE}{domain}:\n{blocks}")

    assert read_config({}) is None
    assert f"Only one usb_uvc {domain} platform is allowed per camera" in (
        capsys.readouterr().out
    )

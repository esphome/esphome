"""Tests for the picture controls of usb_uvc."""

from collections.abc import Callable
from pathlib import Path
import re

from esphome.components import usb_uvc
from esphome.components.usb_uvc import number, select, switch

HEADER = Path(usb_uvc.__file__).parent / "usb_uvc_controls.h"


def test_entities_are_tied_to_their_control(
    generate_main: Callable[[str], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/usb_uvc/usb_uvc_controls.yaml")

    assert "set_control_number(usb_uvc::CONTROL_BRIGHTNESS, " in main_cpp
    assert "set_control(usb_uvc::CONTROL_BRIGHTNESS, value)" in main_cpp
    assert "set_control_switch(usb_uvc::CONTROL_AUTO_EXPOSURE, " in main_cpp
    assert "set_control(usb_uvc::CONTROL_AUTO_EXPOSURE, state)" in main_cpp
    assert "set_control(usb_uvc::CONTROL_POWER_LINE_FREQUENCY, index)" in main_cpp


def test_every_control_has_an_enumerator() -> None:
    enumerators = re.findall(
        r"^  CONTROL_(\w+?)(?: = 0)?,$", HEADER.read_text(), re.MULTILINE
    )

    # The C++ side counts on this order: numbers, switches, select
    assert enumerators == [
        *(key.upper() for key in number.CONTROLS),
        *(key.upper() for key in switch.CONTROLS),
        select.CONF_POWER_LINE_FREQUENCY.upper(),
        "COUNT",
    ]

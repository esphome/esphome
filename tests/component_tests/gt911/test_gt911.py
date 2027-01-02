"""Tests for the gt911 key binary sensor codegen."""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from esphome import config_validation as cv
from esphome.components.esp32 import KEY_BOARD, KEY_VARIANT, VARIANT_ESP32
from esphome.components.gt911.touchscreen import CONFIG_SCHEMA
from esphome.const import CONF_INTERRUPT_PIN, CONF_RESET_PIN, PlatformFramework
from esphome.core import CORE
from tests.component_tests.types import SetCoreConfigCallable


def test_buttons_are_added_sorted_by_index(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Each hub gets its buttons by index, in config order within an index."""
    main_cpp = generate_main(component_config_path("buttons.yaml"))

    adds = re.findall(r"(ts\d)->add_button_binary_sensor\((\w+), (\d)\);", main_cpp)
    assert [a for a in adds if a[0] == "ts1"] == [
        ("ts1", "key0", "0"),
        ("ts1", "key0_again", "0"),
        ("ts1", "key3", "3"),
    ]
    assert [a for a in adds if a[0] == "ts2"] == [("ts2", "other0", "0")]
    defines = {d.name: str(d.value) for d in CORE.defines}
    assert defines["GT911_BUTTON_COUNT"] == "3"


def test_forward_reference_keeps_config_order(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A key whose setup waits on a later key is still added first."""
    main_cpp = generate_main(component_config_path("buttons_forward_ref.yaml"))

    adds = re.findall(r"ts1->add_button_binary_sensor\((\w+), 0\);", main_cpp)
    assert adds == ["key0", "key0_again"]


def test_input_only_interrupt_pin_without_reset_pin(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Without a reset pin the interrupt pin is only read, so GPIO36 (M5Paper) is accepted."""
    main_cpp = generate_main(component_config_path("interrupt_pin_input_only.yaml"))

    assert "ts1->set_interrupt_pin(" in main_cpp
    assert "gpio::Flags::FLAG_INPUT" in main_cpp


def test_input_only_interrupt_pin_with_reset_pin_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The reset pulse drives the interrupt pin to select the I2C address."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: VARIANT_ESP32},
    )
    with pytest.raises(cv.Invalid, match="does not support output pin mode"):
        CONFIG_SCHEMA({CONF_INTERRUPT_PIN: "GPIO36", CONF_RESET_PIN: "GPIO5"})

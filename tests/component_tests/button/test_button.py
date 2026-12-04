"""Tests for the button component"""

from collections.abc import Callable
from pathlib import Path
from typing import Any

import pytest

from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import button
from esphome.core import CORE, ID
from esphome.cpp_generator import MockObj
from tests.component_tests.helpers import INTERNAL_BIT, extract_packed_value


def test_button_is_setup(generate_main):
    """
    When the button is set in the yaml file if should be registered in main
    """
    # Given

    # When
    main_cpp = generate_main("tests/component_tests/button/test_button.yaml")

    # Then
    assert "static wake_on_lan::WakeOnLanButton *const" in main_cpp
    assert ") wake_on_lan::WakeOnLanButton();" in main_cpp
    assert "esphome::app_lists::APP_BUTTON_LIST PROGMEM = {" in main_cpp
    assert "App.register_component" in main_cpp


def test_button_sets_mandatory_fields(generate_main):
    """
    When the mandatory fields are set in the yaml, they should be set in main
    """
    # Given

    # When
    main_cpp = generate_main("tests/component_tests/button/test_button.yaml")

    # Then
    assert (
        'esphome::Application::configure_button(wol_1, ESPHOME_PSTR("wol_test_1"),'
        in main_cpp
    )
    assert "wol_2->set_macaddr(18, 52, 86, 120, 144, 171);" in main_cpp


def test_button_config_value_internal_set(generate_main):
    """
    Test that the "internal" config value is correctly set
    """
    # Given

    # When
    main_cpp = generate_main("tests/component_tests/button/test_button.yaml")

    # Then: wol_1 has internal: true, wol_2 has internal: false
    assert extract_packed_value(main_cpp, "wol_1") & INTERNAL_BIT != 0
    assert extract_packed_value(main_cpp, "wol_2") & INTERNAL_BIT == 0


def _listener_blocks(main_cpp: str) -> str:
    text = " ".join(main_cpp.split())
    if "esphome__listener_blocks PROGMEM" not in text:
        return ""
    start = text.index("ESPHOME_FLASH_CONSTINIT static const struct {")
    return text[start : text.index("esphome::callback_blocks_install(", start)]


def test_button_on_press_is_one_flash_block_per_button(
    generate_main: Callable[[str | Path], str],
) -> None:
    """YAML on_press automations become constant blocks in flash, with no per-button callback list."""
    main_cpp = generate_main("tests/component_tests/button/test_button_on_press.yaml")

    blocks = _listener_blocks(main_cpp)
    assert "esphome::ConstantCallbackBlock<void(), 1> r0;" in blocks
    # btn_b has two automations
    assert "esphome::ConstantCallbackBlock<void(), 2> r1;" in blocks
    assert "__btn_a__pstorage" in blocks
    assert "__btn_b__pstorage" in blocks
    assert "__btn_c__pstorage" not in blocks
    # Installed after the automations are built, so an early press runs none of them
    assert main_cpp.index(
        "esphome::callback_blocks_install((&esphome__listener_blocks), 2);"
    ) > main_cpp.rindex("new(automation_id")
    assert "add_on_press_callback" not in main_cpp


def test_button_without_on_press_has_no_blocks(
    generate_main: Callable[[str | Path], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/button/test_button.yaml")

    assert "callback_blocks_install" not in main_cpp


def test_register_press_listener_adds_to_the_block() -> None:
    """A component's listener is one entry in the button's block, with no callback list."""

    def to_code() -> None:
        button.register_press_listener(
            MockObj("btn"), parent_ref(MockObj("comp")).on_press()
        )

    CORE.add_job(to_code)
    CORE.flush_tasks()
    text = " ".join((CORE.cpp_global_section + CORE.cpp_main_section).split())
    assert "::comp->on_press();" in text
    assert (
        "(::btn)->press_callback_), {(esphome::CallbackBlockHeader::FLASH | 1)}" in text
    )


def test_register_press_listener_method() -> None:
    """method= calls the object's method through the shared method thunk."""
    CORE.config = {}
    obj = cg.new_Pvariable(
        ID("listener", is_declaration=True, type=cg.esphome_ns.class_("Listener"))
    )

    def to_code() -> None:
        button.register_press_listener(
            MockObj("btn"), method=(obj, cg.esphome_ns.class_("Listener"), "on_press")
        )

    CORE.add_job(to_code)
    CORE.flush_tasks()
    text = " ".join(CORE.cpp_main_section.split())
    assert "esphome::callback_method_thunk<(&Listener::on_press)>" in text


@pytest.mark.parametrize(
    "kwargs",
    [{}, {"call": MockObj("x")(), "method": (MockObj("o"), MockObj("C"), "m")}],
)
def test_register_press_listener_needs_call_or_method(kwargs: dict[str, Any]) -> None:
    with pytest.raises(ValueError, match="takes one of call and method"):
        button.register_press_listener(MockObj("btn"), **kwargs)

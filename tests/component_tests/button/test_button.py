"""Tests for the button component"""

from collections.abc import Callable
from pathlib import Path

from esphome.automation import parent_ref
from esphome.components import button
from esphome.core import CORE
from esphome.cpp_generator import MockObj
from tests.component_tests.helpers import (
    INTERNAL_BIT,
    dispatched_entities,
    extract_packed_value,
)
from tests.testing_helpers import get_define_value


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


def test_button_on_press_is_one_dispatch_block_per_button(
    generate_main: Callable[[str | Path], str],
) -> None:
    """YAML on_press automations become one dispatch function, with no per-button callback list."""
    main_cpp = generate_main("tests/component_tests/button/test_button_on_press.yaml")

    assert (
        "void esphome::button::button_press_dispatch(button::Button * esphome__entity) {"
        in main_cpp
    )
    assert "if (esphome__entity == ::btn_a) {" in main_cpp
    assert "if (esphome__entity == ::btn_b) {" in main_cpp
    assert "if (esphome__entity == ::btn_c)" not in main_cpp
    # Only buttons with a block call the function
    table = dispatched_entities(main_cpp)
    assert "__btn_a__pstorage" in table
    assert "__btn_c__pstorage" not in table
    # Flagged after the automations are built, so an early publish runs none of them
    assert main_cpp.index("EntityBase::flag_dispatch_calls(") > main_cpp.rindex(
        "new(automation_id"
    )
    assert "add_on_press_callback" not in main_cpp
    assert get_define_value("USE_BUTTON_PRESS_DISPATCH") is not None


def test_button_without_on_press_has_no_dispatch(
    generate_main: Callable[[str | Path], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/button/test_button.yaml")

    assert "button_press_dispatch" not in main_cpp
    assert get_define_value("USE_BUTTON_PRESS_DISPATCH") is None


def test_register_press_listener_adds_to_dispatch() -> None:
    """A component's listener is one call in the button's dispatch block, with no callback list."""

    def to_code() -> None:
        button.register_press_listener(
            MockObj("btn"), parent_ref(MockObj("comp")).on_press()
        )

    CORE.add_job(to_code)
    CORE.flush_tasks()
    text = " ".join(CORE.cpp_global_section.split())
    assert "if (esphome__entity == ::btn) { ::comp->on_press(); return; }" in text
    assert get_define_value("USE_BUTTON_PRESS_DISPATCH") is not None

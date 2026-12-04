"""Tests for the button component"""

from tests.component_tests.helpers import INTERNAL_BIT, extract_packed_value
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


def test_button_on_press_is_one_dispatch_block_per_button(generate_main):
    """YAML on_press automations become one dispatch function, with no per-button callback list."""
    main_cpp = generate_main("tests/component_tests/button/test_button_on_press.yaml")

    assert (
        "void esphome::button::button_press_dispatch(button::Button * esphome__entity) {\n"
        "  if (esphome__entity == ::btn_a) {\n"
        "    esphome__automation_id__fn();\n"
        "    return;\n"
        "  }\n"
        "  if (esphome__entity == ::btn_b) {\n"
        "    esphome__lambdaaction_id_3__fn();\n"
        "    esphome__lambdaaction_id_4__fn();\n"
        "    return;\n"
        "  }\n"
        "}"
    ) in main_cpp
    assert "::btn_c" not in main_cpp
    assert "add_on_press_callback" not in main_cpp
    assert get_define_value("USE_BUTTON_PRESS_DISPATCH") == "None"


def test_button_without_on_press_has_no_dispatch(generate_main):
    main_cpp = generate_main("tests/component_tests/button/test_button.yaml")

    assert "button_press_dispatch" not in main_cpp
    assert get_define_value("USE_BUTTON_PRESS_DISPATCH") is None

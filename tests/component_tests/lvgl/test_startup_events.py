"""LVGL startup events that can reach other entities run once the listener blocks are installed."""

from collections.abc import Callable
from pathlib import Path


def test_startup_events_after_listeners_installed(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("startup_events.yaml"))
    install = main_cpp.index("esphome::callback_blocks_install(")
    before, after = main_cpp[:install], main_cpp[install:]
    # The text's initial publish reaches text_button through on_value
    assert "lv_text->publish_state(" in after
    # The event handler and the control lambda publish too; the startup publish is the one after the install
    assert before.count("lv_text->publish_state(") == 2
    # The initial focus reaches focus_button through on_focus
    assert "lv_group_focus_obj(focus_widget);" in after
    assert "lv_group_focus_obj(" not in before

"""LVGL encoder and keypad buttons send their keys from the binary sensors' flash listener blocks."""

from collections.abc import Callable
from pathlib import Path
import re

from tests.component_tests.helpers import (
    listener_blocks,
    listener_record,
    static_function_body,
)

EVENT = re.compile(r"::(\w+)->event\((?:::)?(LV_KEY_\w+), esphome__arg_state\);")


def test_key_buttons(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("key_buttons.yaml"))
    blocks = listener_blocks(main_cpp)
    events: dict[str, list[tuple[str, str]]] = {}
    for button in ("enter_button", "left_button", "right_button", "up_button"):
        record = listener_record(blocks, button, "state_callbacks_")
        functions = re.findall(r"\(&(esphome__\w+__listener\w*)\)", record)
        events[button] = [
            EVENT.fullmatch(
                " ".join(static_function_body(main_cpp, f).split())
            ).groups()
            for f in functions
        ]
    encoder, keypad = (listener for listener, _ in events["enter_button"])
    assert encoder != keypad
    assert events == {
        "enter_button": [(encoder, "LV_KEY_ENTER"), (keypad, "LV_KEY_ENTER")],
        "left_button": [(encoder, "LV_KEY_LEFT")],
        "right_button": [(encoder, "LV_KEY_RIGHT")],
        "up_button": [(keypad, "LV_KEY_UP")],
    }
    assert "add_on_state_callback" not in main_cpp

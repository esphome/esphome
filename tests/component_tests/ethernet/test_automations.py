"""Ethernet automations run from function slots, with no Trigger objects."""

from collections.abc import Callable
from pathlib import Path
import re

from ..helpers import delayed_automation, function_body


def _slot_function(main_cpp: str, setter: str) -> str:
    match = re.search(rf"->{setter}\((\w+)\);", main_cpp)
    assert match is not None, setter
    return match.group(1)


def test_automations_use_function_slots(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Inline actions get a plain function; a delay makes the function run an Automation."""
    main_cpp = generate_main(component_config_path("rmii_automations.yaml"))

    connect_fn = _slot_function(main_cpp, "set_on_connect")
    assert "Automation" not in function_body(main_cpp, connect_fn)
    delayed_automation(main_cpp, _slot_function(main_cpp, "set_on_disconnect"))
    assert "Trigger<" not in main_cpp

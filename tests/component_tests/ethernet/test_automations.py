"""Ethernet automations run from function slots, with no Trigger objects."""

from collections.abc import Callable
from pathlib import Path
import re


def _function_body(main_cpp: str, name: str) -> str:
    match = re.search(
        rf"^static void {name}\(\) {{\n(.*?)\n}}$", main_cpp, re.MULTILINE | re.DOTALL
    )
    assert match is not None, name
    return match.group(1).strip()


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

    connect_body = _function_body(main_cpp, _slot_function(main_cpp, "set_on_connect"))
    assert "Automation" not in connect_body

    disconnect_body = _function_body(
        main_cpp, _slot_function(main_cpp, "set_on_disconnect")
    )
    match = re.fullmatch(r"::(\w+)->trigger\(\);", disconnect_body)
    assert match is not None, disconnect_body
    assert f"static Automation<> *const {match.group(1)} =" in main_cpp
    assert "Trigger<" not in main_cpp

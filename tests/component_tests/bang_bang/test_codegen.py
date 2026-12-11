"""Code generation tests for the bang_bang climate."""

from collections.abc import Callable
from pathlib import Path
import re


def _target_body(main_cpp: str, setter: str) -> str:
    """The body of the function passed to ``heater->setter``."""
    match = re.search(rf"heater->{setter}\(TriggerTarget<>\((\w+)\)\);", main_cpp)
    assert match is not None, main_cpp
    body = main_cpp.split(
        f"static bool {match[1]}(::TriggerTargetOp esphome__op) {{", 1
    )[1]
    return body.split("\n}", 1)[0]


def test_stoppable_action_keeps_its_automation(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """An action with a delay keeps an Automation the climate can stop; an inline one is a plain function."""
    main_cpp = generate_main(component_config_path("stoppable_action.yaml"))

    assert "return trigger_target_automation(" in _target_body(
        main_cpp, "set_heat_trigger"
    )
    assert "trigger_target_automation" not in _target_body(main_cpp, "set_idle_trigger")
    assert "heater->set_supports_heat(true);" in main_cpp
    assert "heater->set_cool_trigger(" not in main_cpp

"""Code generation tests for the bang_bang climate."""

from collections.abc import Callable
from pathlib import Path
import re


def _target(main_cpp: str, setter: str) -> tuple[str, str]:
    """What ``heater->setter`` is given, and the body of the function it runs."""
    match = re.search(rf"heater->{setter}\(TriggerTarget<>\((.+?)\)\);", main_cpp)
    assert match is not None, main_cpp
    target = match[1]
    if (name := re.fullmatch(r"trigger_target_\w+<(\w+)>", target)) is None:
        return target, ""
    body = re.split(rf"static \w+ {name[1]}\([^)]*\) {{", main_cpp, maxsplit=1)[1]
    return target, body.split("\n}", 1)[0]


def test_stoppable_action_keeps_its_automation(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """An action with a delay keeps an Automation the climate can stop; an inline one is a plain function."""
    main_cpp = generate_main(component_config_path("stoppable_action.yaml"))

    assert _target(main_cpp, "set_heat_action")[0].startswith(
        "trigger_target_automation<(&"
    )
    idle, idle_body = _target(main_cpp, "set_idle_action")
    assert idle.startswith("trigger_target_call<")
    assert 'ESP_LOGD("main", "idle");' in idle_body
    assert "Automation" not in idle_body
    assert "heater->set_supports_heat(true);" in main_cpp
    assert "heater->set_cool_action(" not in main_cpp

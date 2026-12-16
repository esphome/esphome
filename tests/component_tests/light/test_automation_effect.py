"""Code generated for automation effects: with a delay, inline actions, and one using its own id."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import re

import pytest


@pytest.fixture
def main_cpp(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> str:
    return generate_main(component_config_path("automation_effects.yaml"))


def _target(main_cpp: str, effect_name: str) -> str:
    """What the effect called ``effect_name`` is given as its RunningTriggerTarget function."""
    effect = re.search(
        rf'new\((\w+)\) light::AutomationLightEffect\("{effect_name}"\);', main_cpp
    )
    assert effect is not None, effect_name
    target = re.search(
        rf"\b{effect.group(1)}->set_sequence\(RunningTriggerTarget<>\((.+?)\)\);",
        main_cpp,
    )
    assert target is not None, effect_name
    return target.group(1)


@pytest.mark.parametrize(
    ("effect", "prefix"),
    [
        ("Blink", "trigger_target_automation<"),
        ("Step", "trigger_target_call<"),
        ("Steps", "trigger_target_stoppable<"),
        ("Self", "trigger_target_call<"),
    ],
)
def test_sequence_shape(main_cpp: str, effect: str, prefix: str) -> None:
    """A delay keeps its Automation; inline steps become one function, stoppable once there are two."""
    assert _target(main_cpp, effect).startswith(prefix)


def test_only_the_delay_sequence_has_an_automation(main_cpp: str) -> None:
    assert main_cpp.count("Automation<>();") == 1


def test_inline_steps_end_once_the_effect_stops(main_cpp: str) -> None:
    """Changing the effect from inside a sequence of inline steps ends the rest, as the Automation did."""
    body = _target(main_cpp, "Steps").removeprefix("trigger_target_stoppable<")
    body = body.removesuffix(">")
    assert f"static void {body}(const uint8_t & esphome__running) {{" in main_cpp


def test_sequence_can_reference_its_own_effect(main_cpp: str) -> None:
    """The effect is created before its sequence is built, so an action may use the effect's id."""
    assert "self_effect->get_current_index()" in main_cpp

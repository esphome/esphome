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


def test_delay_sequence_keeps_its_automation(main_cpp: str) -> None:
    body = re.search(
        rf"^static bool {_target(main_cpp, 'Blink')}\(::TriggerTargetOp esphome_op\) {{\n(.*?)^}}$",
        main_cpp,
        re.DOTALL | re.MULTILINE,
    )
    assert body is not None
    assert body.group(1) == (
        "  return trigger_target_automation<true>(::automation_id, esphome_op);\n"
    )


def test_inline_sequence_is_a_plain_function(main_cpp: str) -> None:
    assert _target(main_cpp, "Step").startswith("trigger_target_call<")
    assert main_cpp.count("Automation<>();") == 1


def test_inline_steps_end_once_the_effect_stops(main_cpp: str) -> None:
    """Changing the effect from inside a sequence of inline steps ends the rest, as the Automation did."""
    target = _target(main_cpp, "Steps")
    assert target.startswith("trigger_target_stoppable<")
    body = target.removeprefix("trigger_target_stoppable<").removesuffix(">")
    assert f"static void {body}(const uint8_t & esphome__running) {{" in main_cpp


def test_sequence_can_reference_its_own_effect(main_cpp: str) -> None:
    """The effect is created before its sequence is built, so an action may use the effect's id."""
    assert "self_effect->get_current_index()" in main_cpp
    assert _target(main_cpp, "Self").startswith("trigger_target_call<")

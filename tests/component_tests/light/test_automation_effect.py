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


def _target_body(main_cpp: str, effect_name: str) -> str:
    """The body of the RunningTriggerTarget function the effect called ``effect_name`` is built with."""
    effect = re.search(
        rf'new\((\w+)\) light::AutomationLightEffect\("{effect_name}"\);', main_cpp
    )
    assert effect is not None, effect_name
    target = re.search(
        rf"\b{effect.group(1)}->set_sequence\(RunningTriggerTarget<>\((\w+)\)\);",
        main_cpp,
    )
    assert target is not None, effect_name
    body = re.search(
        rf"^static bool {target.group(1)}\(::TriggerTargetOp esphome_op\) {{\n(.*?)^}}$",
        main_cpp,
        re.DOTALL | re.MULTILINE,
    )
    assert body is not None, target.group(1)
    return body.group(1)


def test_delay_sequence_keeps_its_automation(main_cpp: str) -> None:
    assert _target_body(main_cpp, "Blink") == (
        "  return trigger_target_automation<true>(::automation_id, esphome_op);\n"
    )


def test_inline_sequence_is_a_plain_function(main_cpp: str) -> None:
    body = _target_body(main_cpp, "Step")
    assert "if (esphome_op != ::TriggerTargetOp::TRIGGER_TARGET_OP_TRIGGER)" in body
    assert "Automation" not in body
    assert main_cpp.count("Automation<>();") == 1


def test_inline_steps_end_once_the_effect_stops(main_cpp: str) -> None:
    """Changing the effect from inside a sequence of inline steps ends the rest, as the Automation did."""
    body = _target_body(main_cpp, "Steps")
    assert "(++esphome_generation);" in body
    assert "if (esphome_generation != esphome_run)" in body
    assert "Automation" not in body


def test_sequence_can_reference_its_own_effect(main_cpp: str) -> None:
    """The effect is created before its sequence is built, so an action may use the effect's id."""
    assert "self_effect->get_current_index()" in main_cpp
    assert _target_body(main_cpp, "Self").startswith(
        "  if (esphome_op != ::TriggerTargetOp::TRIGGER_TARGET_OP_TRIGGER)"
    )

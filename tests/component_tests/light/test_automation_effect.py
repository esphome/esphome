"""Code generated for an automation effect with a delay and one made only of inline actions."""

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
    match = re.search(
        rf'AutomationLightEffect\("{effect_name}", RunningTriggerTarget<>\((\w+)\)\);',
        main_cpp,
    )
    assert match is not None, effect_name
    body = re.search(
        rf"^static bool {match.group(1)}\(::TriggerTargetOp esphome__op\) {{\n(.*?)^}}$",
        main_cpp,
        re.DOTALL | re.MULTILINE,
    )
    assert body is not None, match.group(1)
    return body.group(1)


def test_delay_sequence_keeps_its_automation(main_cpp: str) -> None:
    assert _target_body(main_cpp, "Blink") == (
        "  return trigger_target_automation(::automation_id, esphome__op);\n"
    )


def test_inline_sequence_is_a_plain_function(main_cpp: str) -> None:
    body = _target_body(main_cpp, "Step")
    assert "if (esphome__op == ::TriggerTargetOp::TRIGGER_TARGET_OP_TRIGGER)" in body
    assert "Automation" not in body
    assert main_cpp.count("Automation<>();") == 1

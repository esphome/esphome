"""Code generated for several on_turn_on and on_turn_off automations and an on_state one."""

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
    return generate_main(component_config_path("triggers.yaml"))


def _body(main_cpp: str, function: str) -> str:
    """The body of the static function called ``function``."""
    match = re.search(
        rf"^static void {re.escape(function)}\(\) {{\n(.*?)^}}$",
        main_cpp,
        re.DOTALL | re.MULTILINE,
    )
    assert match is not None, function
    return match.group(1)


def _calls(body: str) -> list[str]:
    return re.findall(r"^\s*(\w+)\(\);$", body, re.MULTILINE)


def test_each_on_turn_on_has_its_own_flag_and_filter(main_cpp: str) -> None:
    body = _body(main_cpp, "esphome__lamp__remote_values_callback")
    for index in (0, 1):
        assert main_cpp.count(f"static bool lamp_on_turn_on_{index}_last;") == 1
        assert f"static bool lamp_on_turn_on_{index}_last;" in body


def test_remote_values_callback_runs_the_automations_in_order(main_cpp: str) -> None:
    body = _body(main_cpp, "esphome__lamp__remote_values_callback")
    for index in (0, 1):
        assert (
            f"  bool lamp_on_turn_on_{index}_fired = esphome::internal::change_trigger::entered("
            f"lamp_on_turn_on_{index}_last, ::lamp->remote_values.is_on());"
        ) in body
    filtered = re.findall(
        r"^  if \(\w+_fired && (\w+)\)\n    (\w+)\(\);$", body, re.MULTILINE
    )
    assert [flag for flag, _ in filtered] == [
        "lamp_on_turn_on_0_last",
        "lamp_on_turn_on_1_last",
    ]
    assert "first on" in _body(main_cpp, filtered[0][1])
    assert "second on" in _body(main_cpp, filtered[1][1])
    # Then the on_state one, which has no filter
    unfiltered = re.findall(r"^  (\w+)\(\);$", body, re.MULTILINE)
    assert len(unfiltered) == 1
    assert body.rindex(filtered[1][1]) < body.rindex(unfiltered[0])
    assert "state" in _body(main_cpp, unfiltered[0])


def test_each_on_turn_off_tests_the_light_itself(main_cpp: str) -> None:
    turn_off = _calls(_body(main_cpp, "esphome__lamp__target_state_reached_callback"))
    assert len(turn_off) == 2
    for function, text in zip(turn_off, ("first off", "second off"), strict=True):
        body = _body(main_cpp, function)
        assert body.startswith(
            "  if (!(!::lamp->current_values.is_on()))\n    return;\n"
        )
        assert text in _body(main_cpp, _calls(body)[0])


def test_one_registration_per_callback_list(main_cpp: str) -> None:
    assert main_cpp.count("lamp->add_remote_values_callback(") == 1
    assert (
        "lamp->add_remote_values_callback(esphome__lamp__remote_values_callback);"
        in main_cpp
    )
    assert main_cpp.count("lamp->add_target_state_reached_callback(") == 1
    assert (
        "lamp->add_target_state_reached_callback("
        "esphome__lamp__target_state_reached_callback);" in main_cpp
    )


def test_on_state_can_name_an_on_turn_off_automation(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """on_turn_off is built before on_state, as before, so on_state can use its automation's ID."""
    main_cpp = generate_main(component_config_path("trigger_order.yaml"))
    assert "off_automation->stop();" in main_cpp

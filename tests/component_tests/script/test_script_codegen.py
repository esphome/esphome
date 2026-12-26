"""Code generation of scripts.

Objects are found from the script ids and the links between them, not from auto-numbered
ids, so adding or changing one script does not break the others.
"""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from tests.component_tests.helpers import (
    async_functions,
    constructed,
    fold_entry,
    function_body,
)

CONFIG = "tests/component_tests/script/test_script_codegen.yaml"


def _automation(main_cpp: str, trigger: str) -> str:
    match = re.search(rf"\bnew\((\w+)\) Automation<.*?>\({trigger}\);", main_cpp)
    assert match is not None, trigger
    return match.group(1)


def _actions_of(main_cpp: str, automation: str) -> list[str]:
    return re.findall(rf"\b{automation}->add_action\((\w+)\);", main_cpp)


def _registration(main_cpp: str, var: str) -> int:
    """Where ``var`` is registered as a component; the id must end there, so ``foo`` does not match ``foo_2``."""
    match = re.search(rf"App\.register_component_\({var}[,)]", main_cpp)
    assert match is not None, var
    return match.start()


def _single_action(main_cpp: str, script: str) -> str:
    (action,) = _actions_of(main_cpp, _automation(main_cpp, script))
    return action


def _run_function(main_cpp: str, script: str) -> str:
    """Return the function of the one merged action the script's Automation runs."""
    code = constructed(main_cpp, _single_action(main_cpp, script))
    match = re.match(r"ApplyRunAction<(\w+)[,>]", code)
    assert match is not None, code
    return match.group(1)


def test_inline_actions_merge_into_one_action(generate_main) -> None:
    """A script of inline actions runs them as one merged action of an Automation."""
    main_cpp = generate_main(CONFIG)
    assert constructed(main_cpp, "inline_single") == "script::SingleScript<>()"
    body = function_body(main_cpp, _run_function(main_cpp, "inline_single"))
    assert '"INLINE first"' in body
    assert "counter->value() += 1;" in body
    # A script can be stopped from inside, so the rest of the run checks for it
    assert "if (!esphome__running)\n    return;" in body


def test_one_lambda_action(generate_main) -> None:
    """A single inline action keeps its own action object."""
    main_cpp = generate_main(CONFIG)
    code = constructed(main_cpp, _single_action(main_cpp, "one_action"))
    assert code.startswith("StatelessLambdaAction<>(")
    assert '"ONE action"' in code


def test_modes(generate_main) -> None:
    """Each mode has its own class; max_runs is set on queued and parallel scripts."""
    main_cpp = generate_main(CONFIG)
    assert constructed(main_cpp, "inline_restart") == "script::RestartScript<>()"
    assert constructed(main_cpp, "inline_queued") == "script::QueueingScript<>()"
    assert constructed(main_cpp, "inline_parallel") == "script::ParallelScript<>()"
    assert "inline_queued->set_max_runs(3);" in main_cpp
    assert "inline_parallel->set_max_runs(2);" in main_cpp
    assert re.search(r"App\.register_component_\(inline_queued, \d+\);", main_cpp)
    for script in ("inline_queued", "inline_parallel"):
        code = constructed(main_cpp, _single_action(main_cpp, script))
        assert code.startswith("StatelessLambdaAction<>(")


def test_restart_executes_itself(generate_main) -> None:
    """A script can execute itself; an inline on_stop is one generated function."""
    main_cpp = generate_main(CONFIG)
    body = function_body(main_cpp, _run_function(main_cpp, "inline_restart"))
    assert "::inline_restart->execute();" in body
    stop = re.search(r"\binline_restart->set_on_stop\((\w+)\);", main_cpp)
    assert stop is not None
    assert '"RESTART stopped"' in function_body(main_cpp, stop.group(1))


def test_parameters_by_value(generate_main) -> None:
    """Lambdas take the parameters by value, so ``x *= 2`` compiles in every form."""
    main_cpp = generate_main(CONFIG)
    assert (
        constructed(main_cpp, "with_params")
        == "script::SingleScript<int, std::string>()"
    )
    name = _run_function(main_cpp, "with_params")
    assert re.search(
        rf"static void {name}\(const int & esphome__running, "
        r"const std::remove_cvref_t<int> & x, "
        r"const std::remove_cvref_t<std::string> & s\)",
        main_cpp,
    )
    body = function_body(main_cpp, name)
    assert body.count("[](int x, std::string s) -> void {") == 2
    # A lambda passed to another script copies only the parameters it names
    assert (
        body.count("[](int x, const std::remove_cvref_t<std::string> & s) -> int {")
        == 2
    )
    assert "x *= 2;\n    ESP_LOGI(" in body
    assert '"BY_VALUE again %d", x *= 2' in body
    assert "return x *= 2;" in body
    assert "x *= 2;\n    return x;" in body
    assert body.count("::sink->execute(std::move(esphome__arg_0));") == 2


def test_script_stop_inside(generate_main) -> None:
    """``script.stop`` without an id stops the script it is in; the next action checks."""
    main_cpp = generate_main(CONFIG)
    body = function_body(main_cpp, _run_function(main_cpp, "stops_itself"))
    stop, rest = body.split("::stops_itself->stop();")
    assert '"STOPS start"' in stop
    assert rest.lstrip("\n }").startswith("if (!esphome__running)\n    return;")
    assert '"STOPS not reached"' in rest


def test_calls_itself_with_parameter(generate_main) -> None:
    """A parallel script with a parameter can execute itself from an ``if``."""
    main_cpp = generate_main(CONFIG)
    assert constructed(main_cpp, "calls_itself") == "script::ParallelScript<int>()"
    body = function_body(main_cpp, _run_function(main_cpp, "calls_itself"))
    assert "return n > 0;" in body
    assert "::calls_itself->execute(std::move(esphome__arg_0));" in body


def test_two_delays(generate_main: Callable[[str | Path], str]) -> None:
    """A delay and the runs around it are one ApplyAsyncAction; a run between two delays goes after the first."""
    main_cpp = generate_main(CONFIG)
    first, second = _actions_of(main_cpp, _automation(main_cpp, "two_delays"))
    before, middle = async_functions(main_cpp, first, "ApplyDelayAction")
    body = function_body(main_cpp, before)
    assert '"TWO first"' in body
    assert "counter->value() += 1;" in body
    assert "if (!esphome__running)\n    return;" in body
    assert '"TWO middle"' in function_body(main_cpp, middle)
    # The duration is in the fold's flash entry, not set at boot
    assert f"{first}->set_delay(" not in main_cpp
    none, last = async_functions(main_cpp, second, "ApplyDelayAction")
    assert none == "nullptr"
    assert '"TWO last"' in function_body(main_cpp, last)


# A waiting action with its own type_id keeps its object between its neighbors
TYPE_ID_CASES = [
    pytest.param("named_delay", "my_delay", "DelayAction<>(", "NAMED", id="delay"),
    pytest.param(
        "named_wait", "my_wait", "WaitUntilAction<>(", "NAMED_WAIT", id="wait_until"
    ),
    pytest.param(
        "named_script_wait",
        "my_script_wait",
        "script::ScriptWaitAction<",
        "NAMED_SCRIPT_WAIT",
        id="script_wait",
    ),
]


@pytest.mark.parametrize(("script", "var", "constructor", "text"), TYPE_ID_CASES)
def test_type_id_keeps_its_object(
    generate_main: Callable[[str | Path], str],
    script: str,
    var: str,
    constructor: str,
    text: str,
) -> None:
    """A waiting action with its own type_id stays its plain class between its neighbors."""
    main_cpp = generate_main(CONFIG)
    before, wait, after = _actions_of(main_cpp, _automation(main_cpp, script))
    assert wait == var
    assert constructed(main_cpp, wait).startswith(constructor)
    assert f'"{text} before"' in constructed(main_cpp, before)
    assert f'"{text} after"' in constructed(main_cpp, after)


# A lambda of a waiting action with its own type_id that refers to it by that id
SELF_REFERENCE_CASES = [
    pytest.param("my_delay->num_running_total()", id="delay"),
    pytest.param("my_wait->num_running_total()", id="wait_until"),
]


@pytest.mark.parametrize("expression", SELF_REFERENCE_CASES)
def test_type_id_lambda_refers_to_its_object(
    generate_main: Callable[[str | Path], str], expression: str
) -> None:
    """The object is declared before its own lambda is built, so the lambda can use it."""
    assert expression in generate_main(CONFIG)


def test_delay_in_if_branch(generate_main: Callable[[str | Path], str]) -> None:
    """A delay in a branch takes the inline actions around it, so the branch has one action."""
    main_cpp = generate_main(CONFIG)
    (if_action,) = _actions_of(main_cpp, _automation(main_cpp, "delay_in_if"))
    branch = re.findall(rf"\b{if_action}->add_then_action\((\w+)\);", main_cpp)
    assert len(branch) == 1
    before, after = async_functions(main_cpp, branch[0], "ApplyDelayAction")
    assert '"IF before"' in function_body(main_cpp, before)
    assert '"IF after"' in function_body(main_cpp, after)


# A waiting action with no inline neighbor stays its plain class
ALONE_CASES = [
    pytest.param("only_delay", "DelayAction<>(", id="delay"),
    pytest.param("only_wait_until", "WaitUntilAction<>(", id="wait_until"),
]


@pytest.mark.parametrize(("script", "constructor"), ALONE_CASES)
def test_wait_alone_stays_its_plain_class(
    generate_main: Callable[[str | Path], str], script: str, constructor: str
) -> None:
    """A waiting action with no inline neighbors is its plain class, not a fold."""
    main_cpp = generate_main(CONFIG)
    (wait,) = _actions_of(main_cpp, _automation(main_cpp, script))
    assert constructed(main_cpp, wait).startswith(constructor)


def test_delay_then_script_wait(generate_main: Callable[[str | Path], str]) -> None:
    """A run between a delay and a script.wait goes after the delay; the wait takes the run after it."""
    main_cpp = generate_main(CONFIG)
    delay, wait = _actions_of(main_cpp, _automation(main_cpp, "delay_then_wait"))
    none, after = async_functions(main_cpp, delay, "ApplyDelayAction")
    assert none == "nullptr"
    assert '"WAIT after delay"' in function_body(main_cpp, after)
    none, done = async_functions(main_cpp, wait, "script::ApplyScriptWaitAction")
    assert none == "nullptr"
    assert '"WAIT done"' in function_body(main_cpp, done)


def test_script_wait_fold_keeps_its_script_in_the_entry(
    generate_main: Callable[[str | Path], str],
) -> None:
    """A folded script.wait reads its script from the flash entry, as the script's static address."""
    main_cpp = generate_main(CONFIG)
    (wait,) = _actions_of(main_cpp, _automation(main_cpp, "script_wait_both"))
    entry = fold_entry(main_cpp, wait, "script::ApplyScriptWaitAction")
    assert re.match(
        r"\{\{\{\w+, \w+\}, reinterpret_cast<script::SingleScript<> \*>", entry
    )


# A queued wait and the runs around it are one fold, still a registered component
BOTH_SIDES_CASES = [
    pytest.param("wait_both", "ApplyWaitUntilAction", "WAIT_UNTIL", id="wait_until"),
    pytest.param(
        "script_wait_both",
        "script::ApplyScriptWaitAction",
        "SCRIPT_WAIT",
        id="script_wait",
    ),
]


@pytest.mark.parametrize(("script", "fold", "text"), BOTH_SIDES_CASES)
def test_wait_takes_runs_on_both_sides(
    generate_main: Callable[[str | Path], str], script: str, fold: str, text: str
) -> None:
    """A queued wait and the runs around it are one fold, registered after it is declared."""
    main_cpp = generate_main(CONFIG)
    (wait,) = _actions_of(main_cpp, _automation(main_cpp, script))
    before, after = async_functions(main_cpp, wait, fold)
    assert f'"{text} before"' in function_body(main_cpp, before)
    assert f'"{text} after"' in function_body(main_cpp, after)
    assert main_cpp.index(f"new({wait})") < _registration(main_cpp, wait)


@pytest.mark.parametrize(
    ("script", "check"),
    [
        pytest.param("wait_both", r"\(\[\]\(\) -> bool \{", id="inline"),
        # A condition with state of its own stays an object
        pytest.param(
            "wait_for_object", r"::forcondition_id->check\(level\);", id="object"
        ),
    ],
)
def test_wait_until_condition_is_in_the_fold_entry(
    generate_main: Callable[[str | Path], str], script: str, check: str
) -> None:
    """A folded wait_until checks its condition through a function in its flash entry."""
    main_cpp = generate_main(CONFIG)
    (wait,) = _actions_of(main_cpp, _automation(main_cpp, script))
    entry = fold_entry(main_cpp, wait, "ApplyWaitUntilAction")
    condition = re.match(r"\{\{\{\w+, \w+\}, (\w+), ", entry)[1]
    assert re.search(rf"\bbool {condition}\([^)]*\) \{{\n  return {check}", main_cpp)
    # The entry is its only argument
    assert re.fullmatch(
        r"ApplyWaitUntilAction<\w*>\(\w+\)", constructed(main_cpp, wait)
    )


def test_wait_until_timeout_is_in_the_fold_entry(
    generate_main: Callable[[str | Path], str],
) -> None:
    """A folded wait_until's 2 s timeout is in its flash entry, not set at boot."""
    main_cpp = generate_main(CONFIG)
    (wait,) = _actions_of(main_cpp, _automation(main_cpp, "wait_both"))
    assert "return 2000;" in fold_entry(main_cpp, wait, "ApplyWaitUntilAction")
    assert f"{wait}->set_timeout_value(" not in main_cpp


# A wait_until in a plan that took no inline run: the plan declares the plain object, with its timeout
PLAIN_FROM_PLAN_CASES = [
    pytest.param("lone_wait_with_timeout", "3000", id="alone"),
    pytest.param("wait_then_script_wait", "4000", id="next_to_script_wait"),
]


@pytest.mark.parametrize(("script", "timeout"), PLAIN_FROM_PLAN_CASES)
def test_wait_until_without_runs_is_plain_from_the_plan(
    generate_main: Callable[[str | Path], str], script: str, timeout: str
) -> None:
    """A collected wait_until with no inline neighbor is its plain class, timeout set and registered."""
    main_cpp = generate_main(CONFIG)
    wait = _actions_of(main_cpp, _automation(main_cpp, script))[0]
    assert re.fullmatch(r"WaitUntilAction<>\(\w+\)", constructed(main_cpp, wait))
    assert re.search(
        rf"\b{wait}->set_timeout_value\(.*?return {timeout};", main_cpp, re.DOTALL
    )
    assert main_cpp.index(f"new({wait})") < _registration(main_cpp, wait)


# Scripts whose actions are all waits that register a component
REGISTRATION_ORDER_CASES = [
    pytest.param("wait_then_script_wait", id="wait_until_then_script_wait"),
    pytest.param("order_script_wait_then_wait", id="script_wait_then_wait_until"),
    pytest.param("order_folded_then_plain", id="folded_then_plain"),
    pytest.param("order_named_then_folded", id="own_id_then_folded"),
    pytest.param("order_folded_script_waits", id="folded_script_waits"),
]


@pytest.mark.parametrize("script", REGISTRATION_ORDER_CASES)
def test_waits_register_in_yaml_order(
    generate_main: Callable[[str | Path], str], script: str
) -> None:
    """Every wait registers its component where it is in the YAML, as on dev, even one declared later as a fold."""
    main_cpp = generate_main(CONFIG)
    actions = _actions_of(main_cpp, _automation(main_cpp, script))
    registrations = [_registration(main_cpp, action) for action in actions]
    assert len(registrations) == 2
    assert registrations == sorted(registrations)


def test_wait_until_takes_only_the_run_after(
    generate_main: Callable[[str | Path], str],
) -> None:
    """A wait_until first in the list takes only the run after it."""
    main_cpp = generate_main(CONFIG)
    (wait,) = _actions_of(main_cpp, _automation(main_cpp, "wait_after_only"))
    none, after = async_functions(main_cpp, wait, "ApplyWaitUntilAction")
    assert none == "nullptr"
    assert '"WAIT_UNTIL only after"' in function_body(main_cpp, after)
    # No timeout: the entry's last field is nullptr
    assert fold_entry(main_cpp, wait, "ApplyWaitUntilAction").endswith(
        "__fn, nullptr}}"
    )


def test_manual_automation_id(generate_main) -> None:
    """An automation_id set by hand names the Automation, so a lambda can reach it."""
    main_cpp = generate_main(CONFIG)
    assert _automation(main_cpp, "manual_automation") == "manual_automation_id"
    (action,) = _actions_of(main_cpp, "manual_automation_id")
    assert '"MANUAL"' in constructed(main_cpp, action)


def test_script_wait(generate_main) -> None:
    """``script.wait`` is a component templated on the class of the script it waits for."""
    main_cpp = generate_main(CONFIG)
    (action,) = _actions_of(main_cpp, _automation(main_cpp, "waits"))
    assert (
        constructed(main_cpp, action)
        == "script::ScriptWaitAction<script::SingleScript<>>(inline_single)"
    )
    assert main_cpp.index(f"new({action})") < _registration(main_cpp, action)

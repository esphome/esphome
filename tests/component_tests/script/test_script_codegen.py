"""Code generation of scripts.

Objects are found from the script ids and the links between them, not from auto-numbered
ids, so adding or changing one script does not break the others.
"""

import re

from tests.component_tests.helpers import constructed, function_body

CONFIG = "tests/component_tests/script/test_script_codegen.yaml"


def _automation(main_cpp: str, trigger: str) -> str:
    match = re.search(rf"\bnew\((\w+)\) Automation<.*?>\({trigger}\);", main_cpp)
    assert match is not None, trigger
    return match.group(1)


def _actions_of(main_cpp: str, automation: str) -> list[str]:
    return re.findall(rf"\b{automation}->add_action\((\w+)\);", main_cpp)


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


def _delay_functions(code: str) -> tuple[str, str]:
    match = re.match(r"ApplyDelayAction<(\w+), (\w+)>\(\)$", code)
    assert match is not None, code
    return match.group(1), match.group(2)


def test_delay_takes_the_actions_around_it(generate_main) -> None:
    """A delay and the inline actions before and after it are one ApplyDelayAction."""
    main_cpp = generate_main(CONFIG)
    assert constructed(main_cpp, "with_delay") == "script::SingleScript<>()"
    (delay,) = _actions_of(main_cpp, _automation(main_cpp, "with_delay"))
    before, after = _delay_functions(constructed(main_cpp, delay))
    assert '"DELAY before"' in function_body(main_cpp, before)
    assert '"DELAY after"' in function_body(main_cpp, after)
    assert re.search(rf"\b{delay}->set_delay\(", main_cpp)


def test_two_delays(generate_main) -> None:
    """The run between two delays goes after the first; the second takes only the run after it."""
    main_cpp = generate_main(CONFIG)
    first, second = _actions_of(main_cpp, _automation(main_cpp, "two_delays"))
    before, middle = _delay_functions(constructed(main_cpp, first))
    body = function_body(main_cpp, before)
    assert '"TWO first"' in body
    assert "counter->value() += 1;" in body
    assert "if (!esphome__running)\n    return;" in body
    assert '"TWO middle"' in function_body(main_cpp, middle)
    none, last = _delay_functions(constructed(main_cpp, second))
    assert none == "nullptr"
    assert '"TWO last"' in function_body(main_cpp, last)


def test_delay_alone_stays_a_delay_action(generate_main) -> None:
    """A delay with no inline neighbors is the plain DelayAction."""
    main_cpp = generate_main(CONFIG)
    (delay,) = _actions_of(main_cpp, _automation(main_cpp, "only_delay"))
    assert constructed(main_cpp, delay) == "DelayAction<>()"


def test_delay_before_an_object(generate_main) -> None:
    """Actions that keep their object stay separate after the delay."""
    main_cpp = generate_main(CONFIG)
    delay, wait, done = _actions_of(main_cpp, _automation(main_cpp, "delay_then_wait"))
    none, after = _delay_functions(constructed(main_cpp, delay))
    assert none == "nullptr"
    assert '"WAIT after delay"' in function_body(main_cpp, after)
    assert constructed(main_cpp, wait).startswith("script::ScriptWaitAction<")
    assert '"WAIT done"' in constructed(main_cpp, done)


def test_delay_in_if_branch(generate_main) -> None:
    """A delay in an if branch takes the inline actions of that branch."""
    main_cpp = generate_main(CONFIG)
    match = re.search(r"\b\w+->add_then_action\((\w+)\);", main_cpp)
    assert match is not None
    before, after = _delay_functions(constructed(main_cpp, match.group(1)))
    assert '"IF before"' in function_body(main_cpp, before)
    assert '"IF after"' in function_body(main_cpp, after)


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

"""The calls that code generation writes for a control loop: signs, start output and gap limit."""

from collections.abc import Callable
from pathlib import Path

import pytest

CONFIG = """\
esphome:
  name: control-loop-codegen-test
host:
output:
  - {platform: template, id: o1, type: float, write_action: []}
sensor:
  - {platform: template, id: s1, lambda: "return 1.0;"}
control_loop:
  - platform: pid_loop
    id: loop1
    sensor: s1
    output: o1
    setpoint: 1
"""


@pytest.fixture
def generate_loop(
    tmp_path: Path, generate_main: Callable[[str | Path], str]
) -> Callable[..., str]:
    """main.cpp for one PID loop with these lines added."""

    def generate(*lines: str) -> str:
        path = tmp_path / "control_loop.yaml"
        path.write_text(
            CONFIG + "".join(f"    {line}\n" for line in lines), encoding="utf-8"
        )
        return generate_main(path)

    return generate


@pytest.mark.parametrize(
    ("effect", "lowers", "gains"),
    [("raises", False, "2.0f, 0.5f, 4.0f"), ("lowers", True, "-2.0f, -0.5f, -4.0f")],
)
def test_output_effect_sets_the_sign_of_all_gains(
    effect: str, lowers: bool, gains: str, generate_loop: Callable[..., str]
) -> None:
    main = generate_loop(
        f"output_effect: {effect}", "failure_output: 0%", "kp: 2", "ki: 0.5", "kd: 4"
    )
    assert ("loop1->set_output_lowers(true);" in main) is lowers
    assert f"loop1->set_gains({gains}, 0.0f, 0.0f);" in main


def test_derivative_filter_in_seconds(generate_loop: Callable[..., str]) -> None:
    main = generate_loop(
        "output_effect: raises",
        "failure_output: 0%",
        "kp: 2",
        "td: 3s",
        "derivative_filter: 1500ms",
    )
    assert "loop1->set_gains(2.0f, 0.0f, 6.0f, 1.5f, 0.0f);" in main


@pytest.mark.parametrize(
    ("lines", "failure_set", "initial"),
    [
        # Defaults to the failure output.
        (["failure_output: 80%"], True, "0.8f"),
        # With hold: defaults to min_output.
        (["failure_output: hold", "min_output: 20%"], False, "0.2f"),
        # A configured initial output wins.
        (["failure_output: 80%", "initial_output: 30%"], True, "0.3f"),
    ],
)
def test_initial_output(
    lines: list[str], failure_set: bool, initial: str, generate_loop: Callable[..., str]
) -> None:
    main = generate_loop("output_effect: raises", *lines, "kp: 1")
    assert main.count("set_failure_output") == failure_set
    assert main.count("loop1->set_failure_output(0.8f);") == failure_set
    assert f"loop1->set_initial_output({initial});" in main


@pytest.mark.parametrize(
    ("interval", "limit"), [("500ms", "1.0f"), ("50ms", "0.1f"), ("1ms", "0.1f")]
)
def test_gap_limit_without_kp(
    interval: str, limit: str, generate_loop: Callable[..., str]
) -> None:
    """A purely integral controller integrates a step as at most two update intervals, but not less than 0.1 s: a busy
    main loop may delay each of them. With kp the core derives the limit from Ti."""
    main = generate_loop(
        "output_effect: raises",
        "failure_output: 0%",
        f"update_interval: {interval}",
        "kp: 0",
        "ki: 0.1",
    )
    assert f"loop1->set_gains(0.0f, 0.1f, 0.0f, 0.0f, {limit});" in main


def test_no_gap_limit_with_kp(generate_loop: Callable[..., str]) -> None:
    main = generate_loop(
        "output_effect: raises", "failure_output: 0%", "kp: 1", "ki: 0.1"
    )
    assert "loop1->set_gains(1.0f, 0.1f, 0.0f, 0.0f, 0.0f);" in main

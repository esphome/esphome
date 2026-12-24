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


def test_lowers_negates_all_gains(generate_loop: Callable[..., str]) -> None:
    main = generate_loop(
        "output_effect: lowers", "failure_output: 0%", "kp: 2", "ki: 0.5", "kd: 4"
    )
    assert "loop1->set_output_lowers(true);" in main
    assert "loop1->set_gains(-2.0f, -0.5f, -4.0f, 0.0f);" in main


def test_raises_keeps_the_gains_positive(generate_loop: Callable[..., str]) -> None:
    main = generate_loop(
        "output_effect: raises", "failure_output: 0%", "kp: 2", "ki: 0.5", "kd: 4"
    )
    assert "set_output_lowers" not in main
    assert "loop1->set_gains(2.0f, 0.5f, 4.0f, 0.0f);" in main


def test_initial_output_defaults_to_the_failure_output(
    generate_loop: Callable[..., str],
) -> None:
    main = generate_loop("output_effect: raises", "failure_output: 80%", "kp: 1")
    assert "loop1->set_failure_output(0.8f);" in main
    assert "loop1->set_initial_output(0.8f);" in main


def test_initial_output_with_hold_defaults_to_min_output(
    generate_loop: Callable[..., str],
) -> None:
    main = generate_loop(
        "output_effect: raises", "failure_output: hold", "min_output: 20%", "kp: 1"
    )
    assert "set_failure_output" not in main
    assert "loop1->set_initial_output(0.2f);" in main


def test_configured_initial_output_wins(generate_loop: Callable[..., str]) -> None:
    main = generate_loop(
        "output_effect: raises", "failure_output: 80%", "initial_output: 30%", "kp: 1"
    )
    assert "loop1->set_initial_output(0.3f);" in main


def test_gap_limit_only_without_kp(generate_loop: Callable[..., str]) -> None:
    """A purely integral controller skips steps longer than two update intervals; with kp the core derives it from Ti."""
    lines = ("output_effect: raises", "failure_output: 0%", "update_interval: 500ms")
    assert "loop1->set_max_dt(1.0f);" in generate_loop(*lines, "kp: 0", "ki: 0.1")


def test_no_gap_limit_with_kp(generate_loop: Callable[..., str]) -> None:
    main = generate_loop(
        "output_effect: raises", "failure_output: 0%", "kp: 1", "ki: 0.1"
    )
    assert "set_max_dt" not in main

"""The calls that code generation writes for an ADRC loop: sign of the gain, bandwidths and dead time buffer."""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

CONFIG = """\
esphome:
  name: adrc-loop-codegen-test
host:
output:
  - {platform: template, id: o1, type: float, write_action: []}
sensor:
  - {platform: template, id: s1, lambda: "return 1.0;"}
control_loop:
  - platform: adrc_loop
    id: loop1
    sensor: s1
    output: o1
    setpoint: 1
    failure_output: 0%
    gain: 0.5
    response_time: 8s
"""


@pytest.fixture
def generate_loop(
    tmp_path: Path, generate_main: Callable[[str | Path], str]
) -> Callable[..., str]:
    """main.cpp for one ADRC loop with these lines added."""

    def generate(*lines: str) -> str:
        path = tmp_path / "adrc_loop.yaml"
        path.write_text(
            CONFIG + "".join(f"    {line}\n" for line in lines), encoding="utf-8"
        )
        return generate_main(path)

    return generate


@pytest.mark.parametrize(("effect", "gain"), [("raises", "0.5f"), ("lowers", "-0.5f")])
def test_only_the_gain_takes_the_sign(
    effect: str, gain: str, generate_loop: Callable[..., str]
) -> None:
    """The bandwidths stay positive: wc = 1 / response_time, wo = observer_factor (4) * wc."""
    main = generate_loop(f"output_effect: {effect}")
    assert f"loop1->set_gains({gain}, 0.125f, 0.5f);" in main
    assert "set_delay" not in main


def test_observer_factor(generate_loop: Callable[..., str]) -> None:
    main = generate_loop("output_effect: raises", "observer_factor: 5")
    assert "loop1->set_gains(0.5f, 0.125f, 0.625f);" in main


def test_delay_in_update_intervals(generate_loop: Callable[..., str]) -> None:
    main = generate_loop("output_effect: raises", "update_interval: 500ms", "delay: 1s")
    assert "loop1->set_delay(" in main
    assert ", 2, 0.5f);" in main
    assert re.search(r"static float \w+\[2\];", main)

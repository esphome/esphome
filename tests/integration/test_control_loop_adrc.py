"""An ADRC loop with a dead time against a simulated integrating plant: it reaches the setpoint, rejects an
unmeasured load step, and takes over again without a jump after the sensor reported NaN."""

from __future__ import annotations

import itertools
import re

import pytest

from .log_utils import LineWaiter
from .types import RunCompiledFunction
from .wait_utils import wait_or_fail

PLANT = re.compile(r"tick (\d+) y=([-\d.]+) u=([-\d.]+)")
BACK_TO_AUTO = "[Water raises] State fault -> auto"


@pytest.mark.asyncio
async def test_control_loop_adrc(
    yaml_config: str, run_compiled: RunCompiledFunction
) -> None:
    waiter = LineWaiter()

    def plant(first_tick: int, last_tick: int) -> list[tuple[float, float]]:
        """Measurement and output the plant logged for ticks first_tick..last_tick."""
        return [
            (float(m[2]), float(m[3]))
            for line in waiter.lines
            if (m := PLANT.search(line)) and first_tick <= int(m[1]) <= last_tick
        ]

    async with run_compiled(yaml_config, line_callback=waiter.callback):
        await wait_or_fail(
            waiter.wait_for_each(
                "[Water raises] State start -> auto",
                "tick 200 ",
                "[Water raises] State auto -> fault",
                BACK_TO_AUTO,
                "tick 620 ",
                # The longest wait is 13 s and the run 31 s; the rest is for a slow test host.
                timeout=30.0,
            ),
            60.0,
            "control loop did not run through its states",
        )

    # Reaches the setpoint from 20 °C; the dead time costs some overshoot, and the rest settles with about the
    # response time (2 s): 0.3 K left at 9.5 s.
    assert max(y for y, _ in plant(0, 200)) < 41.5
    assert plant(190, 190)[0][0] == pytest.approx(40.0, abs=0.6)
    # The unmeasured loss of 4 K/s from 10 s needs 0.2 more output: the observer finds it, and the measurement comes
    # back to the setpoint (0.12 K left at 17 s).
    assert min(y for y, _ in plant(200, 340)) > 36.0
    y, u = plant(340, 340)[0]
    assert y == pytest.approx(40.0, abs=0.3)
    assert u == pytest.approx(0.7, abs=0.01)
    # NaN from 17 s to 18 s: the failure output, once the loop has seen it.
    assert all(u == pytest.approx(0.8) for _, u in plant(350, 360))
    # Back in AUTO: the first output continues from the failure output and then moves in small steps (each tick of
    # 50 ms is logged, the loop steps every 100 ms).
    back = next(i for i, line in enumerate(waiter.lines) if BACK_TO_AUTO in line)
    outputs = [
        float(m[3])
        for line in waiter.lines[back:]
        if (m := PLANT.search(line)) and int(m[1]) <= 400
    ]
    assert outputs[0] == pytest.approx(0.8, abs=0.02)
    assert max(abs(b - a) for a, b in itertools.pairwise(outputs)) < 0.03
    # The 0.1 too much for the second the sensor was out lifted the value by about 3 K; it is back at the setpoint
    # with the output that holds it after 31 s.
    y, u = plant(620, 620)[0]
    assert y == pytest.approx(40.0, abs=0.15)
    assert u == pytest.approx(0.7, abs=0.01)

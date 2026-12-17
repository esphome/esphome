"""A PID loop against a simulated plant: it reaches the setpoint, drives the failure output while the sensor reports
NaN and while it publishes nothing, and takes over again when the sensor is back."""

from __future__ import annotations

import re

import pytest

from .log_utils import LineWaiter
from .types import RunCompiledFunction
from .wait_utils import wait_or_fail

PLANT = re.compile(r"tick (\d+) y=([-\d.]+) u=([-\d.]+)")
TO_FAULT = "[Water raises] State auto -> fault"
TO_AUTO = "[Water raises] State fault -> auto"
STEP = "loop step u="


@pytest.mark.asyncio
async def test_control_loop_pid(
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

    def valid_values_at_steps(fault: int) -> list[int]:
        """Valid sensor values counted since the fault-th entry into FAULT, at each control step up to the one that
        returned to AUTO (the last entry)."""
        lines = waiter.lines
        start = [i for i, line in enumerate(lines) if TO_FAULT in line][fault]
        end = next(i for i in range(start, len(lines)) if TO_AUTO in lines[i])
        counts, valid = [], 0
        for line in lines[start:end]:
            if "sensor value" in line and "nan" not in line:
                valid += 1
            elif STEP in line:
                counts.append(valid)
        return [*counts, valid]

    async with run_compiled(yaml_config, line_callback=waiter.callback):
        await wait_or_fail(
            waiter.wait_for_each(
                "[Water raises] State start -> auto",
                "tick 110 ",
                TO_FAULT,
                TO_AUTO,
                "tick 190 ",
                "[Water raises] Measurement timed out",
                "tick 400 ",
                timeout=15.0,
            ),
            30.0,
            "control loop did not run through its states",
        )

    assert sum(TO_FAULT in line for line in waiter.lines) == 2
    assert sum(TO_AUTO in line for line in waiter.lines) == 2
    # The setpoint is reached before the sensor fails (6 s).
    y, _ = plant(110, 110)[0]
    assert y == pytest.approx(40.0, abs=1.0)
    # While the sensor reports NaN (6 s to 8 s), the output is the failure output once the loop has seen it; two
    # valid values are needed to return.
    failed = plant(130, 160)
    assert len(failed) == 4
    assert all(u == pytest.approx(0.8) for _, u in failed)
    # How many values arrive between two steps depends on timing; the return comes at the first step after two.
    steps = valid_values_at_steps(0)
    assert steps[-1] >= 2
    assert all(count < 2 for count in steps[:-1])
    # From the failure output back towards the setpoint, without a jump to a limit.
    back = plant(170, 190)
    assert len(back) == 3
    assert all(0.0 < u < 1.0 for _, u in back)
    # The sensor publishes nothing (10 s to 11 s): FAULT after sensor_timeout, and one value is enough to return.
    silent = plant(210, 220)
    assert len(silent) == 2
    assert all(u == pytest.approx(0.8) for _, u in silent)
    steps = valid_values_at_steps(1)
    assert steps[-1] >= 1
    assert all(count == 0 for count in steps[:-1])
    # Settled again at 20 s.
    assert plant(400, 400)[0][0] == pytest.approx(40.0, abs=1.0)

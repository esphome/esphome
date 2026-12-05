"""PollingComponent updates run from the App poll deadline.

A 50ms poller keeps its cadence under a raised loop interval,
stops on component.suspend, restarts on component.resume, and takes a new
update_interval from component.resume. Plain set_interval lambdas, owned by the
poller and self-keyed, keep their own cadence beside it, through the suspend too.
"""

from __future__ import annotations

import re

import pytest

from .log_utils import LineWaiter
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

DELTA_RE = re.compile(
    r"(RUNNING|SUSPENDED|RESUMED|SLOWED|OWNED|OWNED_SUSPENDED|SELF) delta=(-?\d+)"
)


@pytest.mark.asyncio
async def test_polling_deadline_suspend_resume(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Poller cadence follows the deadline, suspend and resume."""
    waiter = LineWaiter()
    deltas: dict[str, int] = {}

    def on_line(line: str) -> None:
        if match := DELTA_RE.search(line):
            deltas[match[1]] = int(match[2])
        waiter.callback(line)

    async with run_compiled(yaml_config, line_callback=on_line), api_client_connected():
        await wait_or_fail(
            waiter.wait_for("SLOWED delta=", timeout=20.0),
            20.0,
            "SLOWED marker never appeared",
        )

    # ~20 updates per second at 50ms; the 2000ms loop interval would allow 1
    assert deltas["RUNNING"] >= 12, deltas
    assert deltas["SUSPENDED"] == 0, deltas
    # ~10 per second at 100ms; suspend stops only the poller's own update interval
    assert 7 <= deltas["OWNED"] <= 12, deltas
    assert 7 <= deltas["SELF"] <= 12, deltas
    assert 3 <= deltas["OWNED_SUSPENDED"] <= 6, deltas
    assert deltas["RESUMED"] >= 12, deltas
    # ~4 per second at 250ms
    assert 2 <= deltas["SLOWED"] <= 6, deltas

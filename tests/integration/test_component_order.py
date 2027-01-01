"""Components set up and dump their config by descending setup priority, keeping the
YAML order for equal priorities, and shut down in the reverse order."""

import re

import pytest

from .log_utils import LineWaiter
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

STEP_PATTERN = re.compile(r"(?:ORDER|HOOK) (\w+) (\w+)")
# By priority: b and e (800), then a, c and f (600: f sets 600 in YAML, tying with a and c's
# default), g (250), d (-100)
SETUP_ORDER = ["b", "e", "a", "c", "f", "g", "d"]
SHUTDOWN_ORDER = SETUP_ORDER[::-1]


@pytest.mark.asyncio
async def test_component_order(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    waiter = LineWaiter()
    steps: dict[str, list[str]] = {}

    def on_line(line: str) -> None:
        if match := STEP_PATTERN.search(line):
            steps.setdefault(match[2], []).append(match[1])
        waiter.callback(line)

    async with run_compiled(yaml_config, line_callback=on_line):
        await wait_or_fail(
            waiter.wait_for(f"ORDER {SETUP_ORDER[-1]} dump_config"),
            5.0,
            "dump_config did not reach the last component",
            steps=steps,
        )
        async with api_client_connected():
            await wait_or_fail(
                waiter.wait_for(f"HOOK {SHUTDOWN_ORDER[-1]} on_powerdown"),
                5.0,
                "Device did not run the powerdown hooks",
                steps=steps,
            )

    assert steps["setup"] == SETUP_ORDER
    assert steps["dump_config"] == SETUP_ORDER
    for hook in (
        "on_safe_shutdown",
        "on_shutdown",
        "teardown_pending",
        "teardown_done",
        "on_powerdown",
    ):
        assert steps[hook] == SHUTDOWN_ORDER, hook

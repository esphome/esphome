"""debug_scheduler logs its pool and timer lines after releasing the scheduler lock."""

import re

import pytest

from .log_utils import LineWaiter
from .state_utils import assert_device_name, require_service
from .types import APIClientConnectedFactory, RunCompiledFunction

RESULT_RE = re.compile(r"Result phase=(\w+) reacted=(\d+) fired=(\d+)")


@pytest.mark.asyncio
@pytest.mark.parametrize("phase", ["create", "recycle", "trim"])
async def test_scheduler_log_reentry(
    phase: str,
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A raw log callback schedules a timeout on each scheduler line of the phase.

    The host scheduler lock is a non-recursive mutex, so a line logged with the lock held
    hangs the device (or aborts) instead of reporting a result.
    """
    waiter = LineWaiter()
    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        await assert_device_name(client, "sched-log-reentry")
        _, services = await client.list_entities_services()
        await client.execute_service(require_service(services, f"run_{phase}"), {})
        line = await waiter.wait_for(f"Result phase={phase} ", timeout=5.0)

    match = RESULT_RE.search(line)
    assert match is not None, line
    reacted, fired = int(match.group(2)), int(match.group(3))
    assert reacted > 0, f"no scheduler line of the {phase} phase reached the callback"
    assert fired == reacted, (
        f"{reacted} timeouts scheduled from the callback but {fired} fired"
    )

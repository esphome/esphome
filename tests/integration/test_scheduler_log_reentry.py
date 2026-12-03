"""debug_scheduler logs its pool and timer lines after releasing the scheduler lock."""

import re

import pytest

from .log_utils import LineWaiter
from .state_utils import assert_device_name, require_service
from .types import APIClientConnectedFactory, RunCompiledFunction

RESULT_RE = re.compile(r"Reentry: create=(\d+) recycle=(\d+) trim=(\d+) fired=(\d+)")


@pytest.mark.asyncio
@pytest.mark.shared_yaml("scheduler_debug")
async def test_scheduler_log_reentry(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A raw log callback schedules a timeout on the scheduler's create, recycle and trim lines.

    The host scheduler lock is a non-recursive mutex, so a line logged with the lock held
    hangs the device (or aborts) instead of reporting a result.
    """
    waiter = LineWaiter()
    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        await assert_device_name(client, "sched-debug")
        _, services = await client.list_entities_services()
        await client.execute_service(require_service(services, "run_log_reentry"), {})
        line = await waiter.wait_for("Reentry: create=", timeout=5.0)

    match = RESULT_RE.search(line)
    assert match is not None, line
    create, recycle, trim, fired = (int(v) for v in match.groups())
    assert create > 0, "no create line reached the callback"
    assert recycle > 0, "no recycle line reached the callback"
    assert trim > 0, "no trim line reached the callback"
    assert fired == create + recycle + trim, (
        f"{create + recycle + trim} timeouts scheduled from the callback but {fired} fired"
    )

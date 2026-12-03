"""Timeouts stay cancellable from other threads while debug_scheduler dumps the heap."""

import asyncio
import re

import pytest

from .state_utils import assert_device_name, require_service
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

RESULT_RE = re.compile(r"Result: attempts=(\d+) cancel_failed=(\d+) executed=(\d+)")


@pytest.mark.asyncio
async def test_scheduler_debug_dump_cancel(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A background thread cancels and re-adds timeouts across several debug dumps.

    Every cancel targets a timeout that is pending, so it must succeed. Before the fix the
    dump took the items out of the heap while it logged them, and cancels during that window
    returned false.
    """
    loop = asyncio.get_running_loop()
    result: asyncio.Future[tuple[int, int, int]] = loop.create_future()
    dumps_during_run = 0
    running = False

    def on_log_line(line: str) -> None:
        nonlocal dumps_during_run
        if running and "Items: count=" in line:
            dumps_during_run += 1
        if (match := RESULT_RE.search(line)) and not result.done():
            result.set_result(tuple(int(v) for v in match.groups()))

    async with (
        run_compiled(yaml_config, line_callback=on_log_line),
        api_client_connected() as client,
    ):
        await assert_device_name(client, "sched-debug-dump-cancel")
        _, services = await client.list_entities_services()
        service = require_service(services, "run_test")
        running = True
        await client.execute_service(service, {})
        attempts, cancel_failed, executed = await wait_or_fail(
            result, 20.0, "test did not report a result"
        )

    assert dumps_during_run >= 2, f"only {dumps_during_run} debug dumps ran"
    assert attempts > 0
    assert cancel_failed == 0, (
        f"{cancel_failed} of {attempts} cancels missed a pending timeout"
    )
    # Sanity check only: the 60 s timeouts are never due during the ~7 s run, so this does not catch
    # the regression; cancel_failed above does.
    assert executed == 0, f"{executed} timeouts ran that were never due"

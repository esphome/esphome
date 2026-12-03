"""Timeouts stay cancellable from other threads while debug_scheduler dumps the heap."""

import asyncio
import re

import pytest

from .state_utils import assert_device_name, require_service
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

RESULT_RE = re.compile(r"Result: attempts=(\d+) cancel_failed=(\d+) executed=(\d+)")
HEADER_RE = re.compile(r"Items: count=(\d+)")
ENTRY_RE = re.compile(r"next_execution in -?\d+ms at (\d+)")


@pytest.mark.asyncio
@pytest.mark.shared_yaml("scheduler_debug")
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
    # (header count, logged deadlines) per dump that started during the run
    dumps: list[tuple[int, list[int]]] = []
    running = False

    def on_log_line(line: str) -> None:
        if running and not result.done():
            if match := HEADER_RE.search(line):
                dumps.append((int(match.group(1)), []))
            elif dumps and (match := ENTRY_RE.search(line)):
                dumps[-1][1].append(int(match.group(1)))
        if (match := RESULT_RE.search(line)) and not result.done():
            result.set_result(tuple(int(v) for v in match.groups()))

    async with (
        run_compiled(yaml_config, line_callback=on_log_line),
        api_client_connected() as client,
    ):
        await assert_device_name(client, "sched-debug")
        _, services = await client.list_entities_services()
        service = require_service(services, "run_dump_cancel")
        running = True
        await client.execute_service(service, {})
        attempts, cancel_failed, executed = await wait_or_fail(
            result, 20.0, "test did not report a result"
        )

    assert len(dumps) >= 2, f"only {len(dumps)} debug dumps ran"
    # The dump runs on the main loop like the Result log, so every dump above is complete.
    # The header counts items_ before cleanup_() drops cancelled items from the top of the heap.
    for count, deadlines in dumps:
        assert 0 < len(deadlines) <= count, (
            f"{len(deadlines)} entries logged for count={count}"
        )
        # Firing order; timeouts re-added within the same millisecond share a deadline
        assert deadlines == sorted(deadlines), (
            "debug dump entries are not in firing order"
        )
    assert attempts > 0
    assert cancel_failed == 0, (
        f"{cancel_failed} of {attempts} cancels missed a pending timeout"
    )
    # Sanity check only: the 60 s timeouts are never due during the ~7 s run, so this does not catch
    # the regression; cancel_failed above does.
    assert executed == 0, f"{executed} timeouts ran that were never due"

"""debug_scheduler logs after releasing the scheduler lock and keeps timeouts cancellable while it dumps."""

import asyncio
import re

import pytest

from .state_utils import assert_device_name, require_service
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

REENTRY_RE = re.compile(r"Reentry: create=(\d+) recycle=(\d+) trim=(\d+) fired=(\d+)")
RESULT_RE = re.compile(r"Result: attempts=(\d+) cancel_failed=(\d+)")
HEADER_RE = re.compile(r"Items: count=(\d+)")
ENTRY_RE = re.compile(r"next_execution in -?\d+ms at (\d+)")


@pytest.mark.asyncio
async def test_scheduler_debug(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Two runs on one device.

    Log re-entry: a raw log callback schedules a timeout on the scheduler's create, recycle and
    trim lines. The host scheduler lock is a non-recursive mutex, so a line logged with the lock
    held hangs the device (or aborts) instead of reporting a result.

    Dump cancel: a background thread cancels and re-adds timeouts across several debug dumps.
    Every cancel targets a pending timeout, so it must succeed; the old dump took the items out
    of the heap while it logged them, and cancels during that window returned false.
    """
    loop = asyncio.get_running_loop()
    reentry: asyncio.Future[tuple[int, ...]] = loop.create_future()
    result: asyncio.Future[tuple[int, ...]] = loop.create_future()
    # (header count, logged deadlines) per dump that started during the dump-cancel run
    dumps: list[tuple[int, list[int]]] = []
    dump_cancel_running = False

    def on_log_line(line: str) -> None:
        if (match := REENTRY_RE.search(line)) and not reentry.done():
            reentry.set_result(tuple(int(v) for v in match.groups()))
        if dump_cancel_running and not result.done():
            if match := HEADER_RE.search(line):
                # An idle dump can run before the service has scheduled its timeouts
                if count := int(match.group(1)):
                    dumps.append((count, []))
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
        await client.execute_service(require_service(services, "run_log_reentry"), {})
        create, recycle, trim, fired = await wait_or_fail(
            reentry, 5.0, "log re-entry run did not report a result"
        )
        dump_cancel_running = True
        await client.execute_service(require_service(services, "run_dump_cancel"), {})
        attempts, cancel_failed = await wait_or_fail(
            result, 20.0, "dump cancel run did not report a result"
        )

    assert create > 0, "no create line reached the callback"
    assert recycle > 0, "no recycle line reached the callback"
    assert trim > 0, "no trim line reached the callback"
    assert fired == create + recycle + trim, (
        f"{create + recycle + trim} timeouts scheduled from the callback but {fired} fired"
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

"""Background threads cancel timeouts while the main loop runs and removes items."""

import asyncio
import re

import pytest

from .state_utils import assert_device_name, require_service
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

RESULTS_RE = re.compile(
    r"Results: kept_ok=(\d+) kept_missing=(\d+) duplicate=(\d+) cancelled_ran=(\d+)"
)


@pytest.mark.asyncio
async def test_scheduler_concurrent_cancel(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Cancelled timeouts never run and every kept timeout runs exactly once."""
    loop = asyncio.get_running_loop()
    done: asyncio.Future[None] = loop.create_future()
    stats: dict[str, object] = {"errors": [], "results": None}

    def on_log_line(line: str) -> None:
        if "ERROR" in line:
            stats["errors"].append(line)
        if any(s in line.lower() for s in ("segfault", "abort", "assertion")):
            if not done.done():
                done.set_exception(Exception(f"Crash detected: {line}"))
            return
        if match := RESULTS_RE.search(line):
            stats["results"] = tuple(int(g) for g in match.groups())
        if "Concurrent cancel test finished" in line and not done.done():
            done.set_result(None)

    async with (
        run_compiled(yaml_config, line_callback=on_log_line),
        api_client_connected() as client,
    ):
        await assert_device_name(client, "sched-concurrent-cancel")
        _, services = await asyncio.wait_for(
            client.list_entities_services(), timeout=5.0
        )
        await client.execute_service(
            require_service(services, "run_concurrent_cancel_test"), {}
        )
        await wait_or_fail(done, 15.0, "Test timed out", test_stats=stats)

    assert stats["errors"] == [], f"Errors detected: {stats['errors']}"
    # 4 threads x 200 timeouts, every other one cancelled
    assert stats["results"] == (400, 0, 0, 0), f"Unexpected results: {stats['results']}"

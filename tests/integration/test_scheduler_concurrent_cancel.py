"""Background threads cancel timeouts and defer callbacks while the main loop runs them."""

import asyncio
import re

import pytest

from .state_utils import assert_device_name, require_service
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

DECREMENT_RE = re.compile(
    r"Decrement results: self_cancelled=(\d+) early_reclaimed=(-?\d+) reclaimed=(\d+) "
    r"reset_reclaimed=(\d+) cancel_failed=(\d+)"
)
RESULTS_RE = re.compile(
    r"Results: kept_ok=(\d+) kept_missing=(\d+) duplicate=(\d+) cancelled_ran=(\d+) "
    r"cancel_failed=(\d+) reclaimed=(\d+) handshake_timeouts=(\d+) drain_ran=(\d+) "
    r"blocker_ran=(\d+) self_cancelled=(\d+) pre_drain_reclaimed=(\d+)"
)
DEFER_RE = re.compile(
    r"Defer results: executed=(\d+) missing=(\d+) handshake_timeouts=(\d+)"
)
ERROR_RE = re.compile(r"\[E\]\[")


@pytest.mark.asyncio
async def test_scheduler_concurrent_cancel(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Every kept timeout runs once; cancelled ones are reclaimed long before they are due."""
    loop = asyncio.get_running_loop()
    done: asyncio.Future[None] = loop.create_future()
    dec_done: asyncio.Future[None] = loop.create_future()
    defer_done: asyncio.Future[None] = loop.create_future()
    stats: dict[str, object] = {
        "errors": [],
        "results": None,
        "decrement": None,
        "defer": None,
    }

    def on_log_line(line: str) -> None:
        if ERROR_RE.search(line):
            stats["errors"].append(line)
        if any(s in line.lower() for s in ("segfault", "abort", "assertion")):
            # Recorded for the final check too, in case every phase has already finished
            stats["errors"].append(line)
            # Fail whichever phase is still waiting
            if pending := next(
                (f for f in (done, dec_done, defer_done) if not f.done()), None
            ):
                pending.set_exception(Exception(f"Crash detected: {line}"))
            return
        if match := RESULTS_RE.search(line):
            stats["results"] = tuple(int(g) for g in match.groups())
        if "Concurrent cancel test finished" in line and not done.done():
            done.set_result(None)
        if match := DECREMENT_RE.search(line):
            stats["decrement"] = tuple(int(g) for g in match.groups())
        if "Decrement test finished" in line and not dec_done.done():
            dec_done.set_result(None)
        if match := DEFER_RE.search(line):
            stats["defer"] = tuple(int(g) for g in match.groups())
        if "Defer test finished" in line and not defer_done.done():
            defer_done.set_result(None)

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
        await client.execute_service(
            require_service(services, "run_decrement_test"), {}
        )
        await wait_or_fail(dec_done, 10.0, "Decrement test timed out", test_stats=stats)
        await client.execute_service(require_service(services, "run_defer_test"), {})
        await wait_or_fail(defer_done, 10.0, "Defer test timed out", test_stats=stats)

    assert stats["errors"] == [], f"Errors detected: {stats['errors']}"
    results = stats["results"]
    assert results is not None, "No results line"
    # 4 threads x 200 timeouts, every other one cancelled; all 400 cancel targets reclaimed; each of
    # the 40 batches had one timeout that cancelled itself while running
    assert results[:10] == (400, 0, 0, 0, 0, 400, 0, 0, 0, 40), (
        f"Unexpected results: {results}"
    )
    # Before the drain, an exact removed count leaves at most MAX_LOGICALLY_DELETED_ITEMS - 1 behind
    assert results[10] >= 400 - 4, f"Removed count lost increments: {results}"
    # One timeout cancelled itself while running; its decrement kept four cancelled targets below the
    # full-cleanup threshold, so none was reclaimed until the fifth was cancelled
    assert stats["decrement"] == (1, 0, 5, 5, 0), (
        f"Self-cancel decrement lost: {stats['decrement']}"
    )
    # 4 threads x 500 defers, the last of each thread added while the queue was draining with
    # nothing after it: all ran, and none twice
    assert stats["defer"] == (2000, 0, 0), (
        f"Deferred callbacks lost or repeated: {stats['defer']}"
    )

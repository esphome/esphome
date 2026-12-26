"""Integration test that a wait with merged runs around it behaves like separate actions."""

from __future__ import annotations

import asyncio

from aioesphomeapi import UserService
import pytest

from .log_utils import LineWaiter
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_wait_merged_runs(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """For wait_until and script.wait: waiting, continuing at once, the timeout and a stop during the wait."""
    waiter = LineWaiter()

    count = waiter.count

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        _, services = await client.list_entities_services()
        service: dict[str, UserService] = {s.name: s for s in services}

        async def run(action: str, value: int, *logs: str) -> None:
            await client.execute_service(service[action], {"value": value})
            await waiter.wait_for_each(*logs, timeout=5.0)

        async def check_wait(
            log: str, action: str, hold: str, release: str, stop: str
        ) -> None:
            # Two runs wait at once, then both continue with their own argument
            await client.execute_service(service[hold], {})
            await run(action, 1, f"{log} before 1")
            await run(action, 2, f"{log} before 2")
            await asyncio.sleep(0.2)
            assert count(f"{log} after") == 0
            await client.execute_service(service[release], {})
            await waiter.wait_for_each(f"{log} after 1", f"{log} after 2", timeout=5.0)

            # Nothing to wait for: continues at once
            await run(action, 3, f"{log} before 3", f"{log} after 3")

            # A stop during the wait skips the run after it. Run 5 queues behind run 4, so a run 4 that survived the
            # stop would continue first.
            await client.execute_service(service[hold], {})
            await run(action, 4, f"{log} before 4")
            await client.execute_service(service[stop], {})
            await run(action, 5, f"{log} before 5")
            await client.execute_service(service[release], {})
            await waiter.wait_for(f"{log} after 5", timeout=5.0)
            assert count(f"{log} after 4") == 0

        await check_wait("UNTIL", "run_wait", "hold", "release", "stop_wait")
        await check_wait(
            "SCRIPT", "run_script_wait", "block", "unblock", "stop_script_wait"
        )

        # A wait_until's timeout without its condition
        await client.execute_service(service["hold"], {})
        await run("run_wait", 100, "UNTIL before 100", "UNTIL after 100")

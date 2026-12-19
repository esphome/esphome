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

    def count(text: str) -> int:
        return sum(text in line for line in waiter.lines)

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        _, services = await client.list_entities_services()
        service: dict[str, UserService] = {s.name: s for s in services}

        # Two runs wait at once, then both continue with their own argument
        await client.execute_service(service["run_wait"], {"value": 1})
        await client.execute_service(service["run_wait"], {"value": 2})
        await waiter.wait_for_each("WAIT before 1", "WAIT before 2", timeout=5.0)
        await asyncio.sleep(0.2)
        assert count("WAIT after") == 0
        await client.execute_service(service["release"], {})
        await waiter.wait_for_each("WAIT after 1", "WAIT after 2", timeout=5.0)

        # Condition already true: continues at once
        await client.execute_service(service["run_wait"], {"value": 3})
        await waiter.wait_for_each("WAIT before 3", "WAIT after 3", timeout=5.0)

        # Timeout without the condition
        await client.execute_service(service["hold"], {})
        await client.execute_service(service["run_wait"], {"value": 100})
        await waiter.wait_for_each("WAIT before 100", "WAIT after 100", timeout=5.0)

        # A stop during the wait skips the run after it. Run 5 queues behind run 4, so a run 4 that survived the
        # stop would continue first.
        await client.execute_service(service["run_wait"], {"value": 4})
        await waiter.wait_for("WAIT before 4", timeout=5.0)
        await client.execute_service(service["stop_wait"], {})
        await client.execute_service(service["run_wait"], {"value": 5})
        await waiter.wait_for("WAIT before 5", timeout=5.0)
        await client.execute_service(service["release"], {})
        await waiter.wait_for("WAIT after 5", timeout=5.0)
        assert count("WAIT after 4") == 0

        # script.wait: two runs wait at once, then both continue with their own argument
        await client.execute_service(service["block"], {})
        await client.execute_service(service["run_script_wait"], {"value": 1})
        await client.execute_service(service["run_script_wait"], {"value": 2})
        await waiter.wait_for_each("SWAIT before 1", "SWAIT before 2", timeout=5.0)
        await asyncio.sleep(0.2)
        assert count("SWAIT after") == 0
        await client.execute_service(service["unblock"], {})
        await waiter.wait_for_each("SWAIT after 1", "SWAIT after 2", timeout=5.0)

        # The script is not running: continues at once
        await client.execute_service(service["run_script_wait"], {"value": 3})
        await waiter.wait_for_each("SWAIT before 3", "SWAIT after 3", timeout=5.0)

        # A stop during the wait skips the run after it. Run 5 queues behind run 4, so a run 4 that survived the
        # stop would continue first.
        await client.execute_service(service["block"], {})
        await client.execute_service(service["run_script_wait"], {"value": 4})
        await waiter.wait_for("SWAIT before 4", timeout=5.0)
        await client.execute_service(service["stop_script_wait"], {})
        await client.execute_service(service["run_script_wait"], {"value": 5})
        await waiter.wait_for("SWAIT before 5", timeout=5.0)
        await client.execute_service(service["unblock"], {})
        await waiter.wait_for("SWAIT after 5", timeout=5.0)
        assert count("SWAIT after 4") == 0

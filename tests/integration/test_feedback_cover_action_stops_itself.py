"""Integration test for feedback cover actions that stop their own cover midway."""

from __future__ import annotations

import asyncio
from collections.abc import Callable

from aioesphomeapi import CoverInfo, SwitchInfo
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_feedback_cover_action_stops_itself(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """An open, close or stop action that commands its own cover does not run its remaining steps."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        cover = require_entity(entities, "test_cover", CoverInfo)

        async def check(
            command: Callable[[], None], obstacle: str, stop_line: str, rest_line: str
        ) -> None:
            obstacle_key = require_entity(entities, obstacle, SwitchInfo).key
            rest = waiter.count(rest_line)
            command()
            await waiter.wait_count(rest_line, rest + 1)
            stopped = waiter.count(stop_line)
            client.switch_command(obstacle_key, True)
            command()
            await waiter.wait_count(stop_line, stopped + 1)
            # The remaining step would run in the same loop pass as the stop
            await asyncio.sleep(0.3)
            assert waiter.count(rest_line) == rest + 1
            client.switch_command(obstacle_key, False)

        await check(
            lambda: client.cover_command(key=cover.key, position=1.0),
            "open_obstacle",
            "STOP REST",
            "OPEN REST",
        )
        await check(
            lambda: client.cover_command(key=cover.key, position=0.0),
            "close_obstacle",
            "STOP REST",
            "CLOSE REST",
        )
        await check(
            lambda: client.cover_command(key=cover.key, stop=True),
            "stop_obstacle",
            "OPEN REST",
            "STOP REST",
        )

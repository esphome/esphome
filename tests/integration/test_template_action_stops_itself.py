"""Integration test for template switch, lock and cover actions that stop their own entity midway."""

from __future__ import annotations

import asyncio
from collections.abc import Callable

from aioesphomeapi import ButtonInfo, CoverInfo, LockCommand, LockInfo, SwitchInfo
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_template_action_stops_itself(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """An action that stops its own entity does not run its remaining steps."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        obstacle = require_entity(entities, "obstacle", SwitchInfo)
        switch = require_entity(entities, "test_switch", SwitchInfo)
        lock = require_entity(entities, "test_lock", LockInfo)
        cover = require_entity(entities, "test_cover", CoverInfo)
        stop_tilt = require_entity(entities, "stop_tilt", ButtonInfo)

        def with_obstacle(on: bool, command: Callable[[], None]) -> Callable[[], None]:
            def run() -> None:
                client.switch_command(obstacle.key, on)
                command()

            return run

        async def check(
            runs_to_end: Callable[[], None],
            stops_itself: Callable[[], None],
            stop_line: str,
            rest_line: str,
        ) -> None:
            rest = waiter.count(rest_line)
            runs_to_end()
            await waiter.wait_count(rest_line, rest + 1)
            stopped = waiter.count(stop_line)
            stops_itself()
            await waiter.wait_count(stop_line, stopped + 1)
            # The remaining step would run in the same loop pass as the stop
            await asyncio.sleep(0.3)
            assert waiter.count(rest_line) == rest + 1

        async def check_obstacle(
            command: Callable[[], None], stop_line: str, rest_line: str
        ) -> None:
            await check(
                with_obstacle(False, command),
                with_obstacle(True, command),
                stop_line,
                rest_line,
            )

        await check_obstacle(
            lambda: client.switch_command(switch.key, True),
            "SWITCH OFF RAN",
            "SWITCH ON REST",
        )
        await check_obstacle(
            lambda: client.lock_command(key=lock.key, command=LockCommand.LOCK),
            "UNLOCK RAN",
            "LOCK ACTION REST",
        )
        await check_obstacle(
            lambda: client.lock_command(key=lock.key, command=LockCommand.OPEN),
            "UNLOCK RAN",
            "OPEN ACTION REST",
        )
        await check_obstacle(
            lambda: client.cover_command(key=cover.key, position=0.5),
            "COVER STOP RAN",
            "COVER POSITION REST 0.5",
        )
        # Obstacle off: a tilt above 0.6 stops the tilt from its own action
        await check(
            with_obstacle(False, lambda: client.cover_command(key=cover.key, tilt=0.3)),
            with_obstacle(False, lambda: client.cover_command(key=cover.key, tilt=0.9)),
            "COVER STOP TILT REST",
            "COVER TILT REST 0.3",
        )
        assert waiter.count("COVER TILT REST 0.9") == 0
        # Obstacle on: stop tilt tilts the cover, which stops the stop tilt action
        await check_obstacle(
            lambda: client.button_command(stop_tilt.key),
            "COVER TILT REST 0.3",
            "COVER STOP TILT REST",
        )

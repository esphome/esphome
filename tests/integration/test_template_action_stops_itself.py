"""Integration test for template switch, lock, cover and valve actions that command their own entity midway."""

from __future__ import annotations

from collections.abc import Callable

from aioesphomeapi import (
    ButtonInfo,
    CoverInfo,
    LockCommand,
    LockInfo,
    SwitchInfo,
    ValveInfo,
)
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.shared_yaml("template_actions")
@pytest.mark.asyncio
async def test_template_action_stops_itself(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """An action that stops its own entity does not run its remaining steps; an open action runs them."""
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
        valve = require_entity(entities, "test_valve", ValveInfo)
        stop_tilt = require_entity(entities, "stop_tilt", ButtonInfo)

        async def clear_obstacle() -> None:
            """Turn the obstacle off; once that logs, any step after a stop has logged too."""
            off = waiter.count("OBSTACLE OFF")
            client.switch_command(obstacle.key, True)
            client.switch_command(obstacle.key, False)
            await waiter.wait_count("OBSTACLE OFF", off + 1)

        async def check(
            command: Callable[[], None], stop_line: str, rest_line: str
        ) -> None:
            rest = waiter.count(rest_line)
            command()
            await waiter.wait_count(rest_line, rest + 1)
            stopped = waiter.count(stop_line)
            client.switch_command(obstacle.key, True)
            command()
            await waiter.wait_count(stop_line, stopped + 1)
            await clear_obstacle()
            assert waiter.count(rest_line) == rest + 1

        await check(
            lambda: client.switch_command(switch.key, True),
            "SWITCH OFF RAN",
            "SWITCH ON REST",
        )
        await check(
            lambda: client.lock_command(key=lock.key, command=LockCommand.LOCK),
            "UNLOCK RAN",
            "LOCK ACTION REST",
        )
        await check(
            lambda: client.lock_command(key=lock.key, command=LockCommand.OPEN),
            "UNLOCK RAN",
            "OPEN ACTION REST",
        )
        await check(
            lambda: client.cover_command(key=cover.key, position=0.5),
            "COVER STOP RAN",
            "COVER POSITION REST 0.5",
        )
        # A tilt above 0.6 stops the tilt from its own action
        client.cover_command(key=cover.key, tilt=0.3)
        await waiter.wait_count("COVER TILT REST 0.3", 1)
        stopped = waiter.count("COVER STOP TILT REST")
        client.cover_command(key=cover.key, tilt=0.9)
        await waiter.wait_count("COVER STOP TILT REST", stopped + 1)
        await clear_obstacle()
        assert waiter.count("COVER TILT REST 0.9") == 0
        # Stop tilt tilts the cover, which stops the stop tilt action
        await check(
            lambda: client.button_command(stop_tilt.key),
            "COVER TILT REST 0.3",
            "COVER STOP TILT REST",
        )

        # Open actions are not stopped by a command to their own entity, so they run to their end
        for command, ran_line, rest_line in (
            (
                lambda: client.cover_command(key=cover.key, position=1.0),
                "COVER STOP RAN",
                "COVER OPEN REST",
            ),
            (
                lambda: client.valve_command(key=valve.key, position=1.0),
                "VALVE CLOSE RAN",
                "VALVE OPEN REST",
            ),
        ):
            ran = waiter.count(ran_line)
            command()
            await waiter.wait_count(rest_line, 1)
            assert waiter.count(ran_line) == ran + 1

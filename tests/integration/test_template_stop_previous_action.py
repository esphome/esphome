"""Integration test for template switch, lock, valve and cover stopping the previous action on a new command."""

from __future__ import annotations

import asyncio
from collections.abc import Callable

from aioesphomeapi import CoverInfo, LockCommand, LockInfo, SwitchInfo, ValveInfo
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_template_stop_previous_action(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A delayed action is stopped by the next command and runs to its end otherwise."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        switch = require_entity(entities, "test_switch", SwitchInfo)
        lock = require_entity(entities, "test_lock", LockInfo)
        valve = require_entity(entities, "test_valve", ValveInfo)
        cover = require_entity(entities, "test_cover", CoverInfo)

        # Each delayed action logs its DONE line 1s after the command
        async def check(
            start: Callable[[], None],
            interrupt: Callable[[], None],
            interrupt_line: str,
            done_line: str,
        ) -> None:
            done = waiter.count(done_line)
            interrupted = waiter.count(interrupt_line)
            start()
            await asyncio.sleep(0.2)
            interrupt()
            await waiter.wait_count(interrupt_line, interrupted + 1)
            await asyncio.sleep(1.3)
            assert waiter.count(done_line) == done
            # The previous action is now one with no delay; stopping it does not stop this one
            start()
            await waiter.wait_count(done_line, done + 1, timeout=3.0)

        await check(
            lambda: client.switch_command(switch.key, True),
            lambda: client.switch_command(switch.key, False),
            "SWITCH OFF RAN",
            "SWITCH ON DONE",
        )
        await check(
            lambda: client.lock_command(key=lock.key, command=LockCommand.LOCK),
            lambda: client.lock_command(key=lock.key, command=LockCommand.UNLOCK),
            "UNLOCK RAN",
            "LOCK DONE",
        )
        await check(
            lambda: client.lock_command(key=lock.key, command=LockCommand.LOCK),
            lambda: client.lock_command(key=lock.key, command=LockCommand.OPEN),
            "OPEN RAN",
            "LOCK DONE",
        )
        await check(
            lambda: client.valve_command(key=valve.key, position=1.0),
            lambda: client.valve_command(key=valve.key, stop=True),
            "VALVE STOP RAN",
            "VALVE OPEN DONE",
        )
        await check(
            lambda: client.valve_command(key=valve.key, position=1.0),
            lambda: client.valve_command(key=valve.key, position=0.0),
            "VALVE CLOSE RAN",
            "VALVE OPEN DONE",
        )
        await check(
            lambda: client.cover_command(key=cover.key, position=1.0),
            lambda: client.cover_command(key=cover.key, stop=True),
            "COVER STOP RAN",
            "COVER OPEN DONE",
        )
        await check(
            lambda: client.cover_command(key=cover.key, position=1.0),
            lambda: client.cover_command(key=cover.key, position=0.0),
            "COVER CLOSE RAN",
            "COVER OPEN DONE",
        )

"""Integration test for template switch, lock, valve and cover stopping the previous action on a new command."""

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
        switch = require_entity(entities, "slow_switch", SwitchInfo)
        lock = require_entity(entities, "slow_lock", LockInfo)
        valve = require_entity(entities, "slow_valve", ValveInfo)
        cover = require_entity(entities, "slow_cover", CoverInfo)

        barrier = require_entity(entities, "barrier", ButtonInfo)

        # Commands on one connection run in order, so the interrupt lands in the start's delay and
        # the barrier logs after every action started before it would have ended
        async def check(
            start: Callable[[], None],
            interrupt: Callable[[], None],
            interrupt_line: str,
            done_line: str,
            restart: bool = False,
        ) -> None:
            done = waiter.count(done_line)
            interrupted = waiter.count(interrupt_line)
            passed = waiter.count("BARRIER PASSED")
            start()
            interrupt()
            if restart:
                # The previous action is now one with no delay; stopping it does not stop this one
                start()
            client.button_command(barrier.key)
            await waiter.wait_count(interrupt_line, interrupted + 1)
            await waiter.wait_count("BARRIER PASSED", passed + 1)
            assert waiter.count(done_line) == done + restart

        await check(
            lambda: client.switch_command(switch.key, True),
            lambda: client.switch_command(switch.key, False),
            "slow switch off ran",
            "slow switch on done",
        )
        await check(
            lambda: client.switch_command(switch.key, True),
            lambda: client.switch_command(switch.key, False),
            "slow switch off ran",
            "slow switch on done",
            restart=True,
        )
        await check(
            lambda: client.lock_command(key=lock.key, command=LockCommand.LOCK),
            lambda: client.lock_command(key=lock.key, command=LockCommand.UNLOCK),
            "slow unlock ran",
            "slow lock done",
        )
        await check(
            lambda: client.lock_command(key=lock.key, command=LockCommand.LOCK),
            lambda: client.lock_command(key=lock.key, command=LockCommand.UNLOCK),
            "slow unlock ran",
            "slow lock done",
            restart=True,
        )
        await check(
            lambda: client.lock_command(key=lock.key, command=LockCommand.LOCK),
            lambda: client.lock_command(key=lock.key, command=LockCommand.OPEN),
            "slow open ran",
            "slow lock done",
        )
        await check(
            lambda: client.valve_command(key=valve.key, position=1.0),
            lambda: client.valve_command(key=valve.key, stop=True),
            "slow valve stop ran",
            "slow valve open done",
            restart=True,
        )
        await check(
            lambda: client.valve_command(key=valve.key, position=1.0),
            lambda: client.valve_command(key=valve.key, position=0.0),
            "slow valve close ran",
            "slow valve open done",
        )
        await check(
            lambda: client.cover_command(key=cover.key, position=1.0),
            lambda: client.cover_command(key=cover.key, stop=True),
            "slow cover stop ran",
            "slow cover open done",
            restart=True,
        )
        await check(
            lambda: client.cover_command(key=cover.key, position=1.0),
            lambda: client.cover_command(key=cover.key, position=0.0),
            "slow cover close ran",
            "slow cover open done",
        )

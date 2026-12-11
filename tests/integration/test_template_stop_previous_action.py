"""Integration test for template switch, lock, valve and cover stopping the previous action on a new command."""

from __future__ import annotations

from collections.abc import Callable
from functools import partial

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

        switch_on = partial(client.switch_command, switch.key, True)
        switch_off = partial(client.switch_command, switch.key, False)
        lock_lock = partial(client.lock_command, key=lock.key, command=LockCommand.LOCK)
        lock_unlock = partial(
            client.lock_command, key=lock.key, command=LockCommand.UNLOCK
        )
        lock_open = partial(client.lock_command, key=lock.key, command=LockCommand.OPEN)
        valve_open = partial(client.valve_command, key=valve.key, position=1.0)
        valve_close = partial(client.valve_command, key=valve.key, position=0.0)
        valve_stop = partial(client.valve_command, key=valve.key, stop=True)
        cover_open = partial(client.cover_command, key=cover.key, position=1.0)
        cover_close = partial(client.cover_command, key=cover.key, position=0.0)
        cover_stop = partial(client.cover_command, key=cover.key, stop=True)

        # Start, interrupt, the interrupt's line, the start's last line (both after "slow "), and
        # whether the start runs again; stopping that previous action, which has no delay, does
        # not stop the new one
        cases: list[tuple[Callable[[], None], Callable[[], None], str, str, bool]] = [
            (switch_on, switch_off, "switch off ran", "switch on done", False),
            (switch_on, switch_off, "switch off ran", "switch on done", True),
            (lock_lock, lock_unlock, "unlock ran", "lock done", False),
            (lock_lock, lock_unlock, "unlock ran", "lock done", True),
            (lock_lock, lock_open, "open ran", "lock done", False),
            (valve_open, valve_stop, "valve stop ran", "valve open done", True),
            (valve_open, valve_close, "valve close ran", "valve open done", False),
            (cover_open, cover_stop, "cover stop ran", "cover open done", True),
            (cover_open, cover_close, "cover close ran", "cover open done", False),
        ]

        # Commands on one connection run in order, so the interrupt lands in the start's delay and
        # the barrier logs after every action started before it would have ended
        for start, interrupt, interrupt_text, done_text, restart in cases:
            interrupt_line = f"slow {interrupt_text}"
            done_line = f"slow {done_text}"
            done = waiter.count(done_line)
            interrupted = waiter.count(interrupt_line)
            passed = waiter.count("BARRIER PASSED")
            start()
            interrupt()
            if restart:
                start()
            client.button_command(barrier.key)
            await waiter.wait_count(interrupt_line, interrupted + 1)
            await waiter.wait_count("BARRIER PASSED", passed + 1)
            assert waiter.count(done_line) == done + restart, interrupt_line

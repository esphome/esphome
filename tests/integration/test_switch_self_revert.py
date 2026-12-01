"""Integration test for a switch that turns itself back from its own trigger.

A nested change runs inside the outer dispatch, so each trigger must still run exactly once and the
switch must end on the reverted state.
"""

from __future__ import annotations

from collections.abc import Awaitable

from aioesphomeapi import EntityState, SwitchState
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity, subscribe_after_initial_states
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_switch_self_revert(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """on_turn_on and on_turn_off each run once when the switch reverts itself."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        guard = require_entity(entities, "guard_switch", exact=True)
        keep_on = require_entity(entities, "keep_on_switch", exact=True)
        sync = require_entity(entities, "sync", exact=True)
        sub = await subscribe_after_initial_states(client, entities)
        assert sub.initial_states[keep_on.key].state is True

        def ends_on(key: int, value: bool) -> Awaitable[EntityState]:
            return sub.waiter.expect(
                lambda s: (
                    isinstance(s, SwitchState) and s.key == key and s.state is value
                ),
                label=f"switch {key} ends {value}",
            )

        async def sync_after(count: int) -> None:
            # The button press is handled after every change the command caused has run
            client.button_command(sync.key)
            await waiter.wait_count("SYNC MARKER", count, timeout=5.0)

        # Restoring the initial states at boot runs the triggers too; count from here
        await sync_after(1)
        boot = {
            line: waiter.count(line)
            for line in (
                "GUARD on_turn_on",
                "GUARD on_turn_off",
                "KEEP on_turn_on",
                "KEEP on_turn_off",
            )
        }

        def ran(line: str) -> int:
            return waiter.count(line) - boot[line]

        guard_off = ends_on(guard.key, False)
        client.switch_command(guard.key, True)
        await sync_after(2)
        await guard_off
        assert ran("GUARD on_turn_on") == 1
        assert ran("GUARD on_turn_off") == 1

        keep_on_on = ends_on(keep_on.key, True)
        client.switch_command(keep_on.key, False)
        await sync_after(3)
        await keep_on_on
        assert ran("KEEP on_turn_off") == 1
        assert ran("KEEP on_turn_on") == 1

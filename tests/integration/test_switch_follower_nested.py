"""Integration test for switch followers when a follower changes the source during the dispatch.

The copy's on_turn_on turns the source back off while the source's state dispatch runs, so every
follower must end on the source's final state, not the value of the outer call.
"""

from __future__ import annotations

from aioesphomeapi import EntityState
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity, subscribe_after_initial_states
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_switch_follower_nested(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Source, copy and binary sensor follower all end off."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        source = require_entity(entities, "source", exact=True)
        copy = require_entity(entities, "copy", exact=True)
        follower = require_entity(entities, "follower", exact=True)
        sync = require_entity(entities, "sync", exact=True)
        latest: dict[int, EntityState] = {}
        sub = await subscribe_after_initial_states(
            client, entities, on_state=lambda s: latest.__setitem__(s.key, s)
        )
        latest.update(sub.initial_states)

        client.switch_command(source.key, True)
        # The button press is handled after every change the command caused has run
        client.button_command(sync.key)
        await waiter.wait_count("SYNC MARKER", 1, timeout=5.0)

        assert latest[source.key].state is False
        assert latest[copy.key].state is False
        assert latest[follower.key].state is False

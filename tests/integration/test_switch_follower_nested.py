"""Integration test for switch followers when a follower changes the source while its listeners run.

The copy's on_turn_on turns the source back off from inside the source's listeners, so every follower
must end on the source's final state, as on dev.
"""

from __future__ import annotations

import asyncio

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
        sub = await subscribe_after_initial_states(client, entities)
        assert all(
            sub.initial_states[e.key].state is False for e in (source, copy, follower)
        )

        # Each starts off, so an off state after the command is its state after the nested change;
        # the API sends the state at send time, so the brief on is usually not seen
        ended_off = [
            sub.waiter.expect(
                lambda s, key=entity.key: s.key == key and s.state is False,
                label=entity.object_id,
            )
            for entity in (source, copy, follower)
        ]
        client.switch_command(source.key, True)
        await waiter.wait_count("COPY TURNED ON", 1, timeout=5.0)
        await asyncio.gather(*ended_off)

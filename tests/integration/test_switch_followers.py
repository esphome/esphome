"""Integration test: a copy switch and a switch binary sensor follow their source switch."""

from __future__ import annotations

import asyncio

import pytest

from .state_utils import require_entity, subscribe_after_initial_states
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_switch_followers(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """The copy and the binary sensor turn on and off with the source."""
    async with run_compiled(yaml_config), api_client_connected() as client:
        entities, _ = await client.list_entities_services()
        source = require_entity(entities, "source", exact=True)
        followers = [
            require_entity(entities, name, exact=True) for name in ("copy", "follower")
        ]
        sub = await subscribe_after_initial_states(client, entities)

        for state in (True, False):
            waits = [
                sub.waiter.expect(
                    lambda s, key=entity.key, state=state: (
                        s.key == key and s.state is state
                    ),
                    label=f"{entity.object_id} {state}",
                )
                for entity in followers
            ]
            client.switch_command(source.key, state)
            await asyncio.gather(*waits)

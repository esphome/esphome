"""Entities of external components that set their name on the device."""

from __future__ import annotations

import pytest

from esphome.helpers import fnv1_hash_name

from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_runtime_entity_names(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A name set before App.setup() is kept, and the entities around it get their own record."""
    async with run_compiled(yaml_config), api_client_connected() as client:
        entities, _ = await client.list_entities_services()
    assert {entity.name: entity.key for entity in entities} == {
        name: fnv1_hash_name(name)
        for name in ("Named Before Setup", "Named In Setup", "Fixed Name")
    }

"""Entities of external components that set their name on the device."""

from __future__ import annotations

from aioesphomeapi import EntityCategory
import pytest

from esphome.helpers import fnv1_hash_name

from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_runtime_entity_names(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A name set before App.setup() is kept or changed in setup(), on the main device and on a sub-device."""
    async with run_compiled(yaml_config), api_client_connected() as client:
        entities, _ = await client.list_entities_services()
        pump = (await client.device_info()).devices[0].device_id
    assert {(entity.device_id, entity.name): entity.key for entity in entities} == {
        (0, "Named Before Setup"): fnv1_hash_name("Named Before Setup"),
        (0, "Named In Setup"): fnv1_hash_name("Named In Setup"),
        (0, "Renamed In Setup"): fnv1_hash_name("Renamed In Setup"),
        (0, "Fixed Name"): fnv1_hash_name("Fixed Name"),
        # An entity without a name of its own is sent without one; its key is made from the device's name
        (pump, ""): fnv1_hash_name("Pump"),
        (pump, "Renamed In Setup"): fnv1_hash_name("Renamed In Setup"),
        (pump, "Moved"): fnv1_hash_name("Moved"),
    }
    moved = next(entity for entity in entities if entity.name == "Moved")
    assert moved.unit_of_measurement == "L"
    assert moved.entity_category is EntityCategory.DIAGNOSTIC

"""Integration test for an automation light effect that turns its own light off midway."""

from __future__ import annotations

import asyncio

from aioesphomeapi import LightInfo, SwitchInfo
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_light_automation_effect_stops_itself(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Turning the light off from the effect stops the effect before its remaining steps."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        obstacle = require_entity(entities, "obstacle", SwitchInfo)
        light = require_entity(entities, "test_light", LightInfo)

        # Without the obstacle the sequence runs to its end, again on every loop pass
        client.light_command(key=light.key, state=True, effect="Check")
        await waiter.wait_count("EFFECT REST", 1)
        off = waiter.count("LIGHT OFF")
        client.light_command(key=light.key, state=False)
        await waiter.wait_count("LIGHT OFF", off + 1)
        rest = waiter.count("EFFECT REST")

        client.switch_command(obstacle.key, True)
        client.light_command(key=light.key, state=True, effect="Check")
        await waiter.wait_count("LIGHT OFF", off + 2)
        # The remaining step would run in the same loop pass as the stop
        await asyncio.sleep(0.3)
        assert waiter.count("EFFECT REST") == rest

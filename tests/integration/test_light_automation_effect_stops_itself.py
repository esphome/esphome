"""Integration test for automation light effects that are stopped midway."""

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
    """Turning the light off stops the effect before its remaining steps."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        obstacle = require_entity(entities, "obstacle", SwitchInfo)
        light = require_entity(entities, "test_light", LightInfo)
        # Both entities log their OFF marker once at boot
        await waiter.wait_count("LIGHT OFF", 1)
        await waiter.wait_count("OBSTACLE OFF", 1)

        # Without the obstacle the sequence runs to its end, again on every loop pass
        client.light_command(key=light.key, state=True, effect="Check")
        await waiter.wait_count("EFFECT REST", 2)
        client.light_command(key=light.key, state=False)
        await waiter.wait_count("LIGHT OFF", 2)
        rest = waiter.count("EFFECT REST")

        # The effect turns its own light off
        client.switch_command(obstacle.key, True)
        client.light_command(key=light.key, state=True, effect="Check")
        await waiter.wait_count("LIGHT OFF", 3)
        client.switch_command(obstacle.key, False)
        await waiter.wait_count("OBSTACLE OFF", 2)
        assert waiter.count("EFFECT REST") == rest

        # A sequence that waits starts again only after it ends
        client.light_command(key=light.key, state=True, effect="Slow")
        await waiter.wait_count("SLOW START", 2)
        assert waiter.count("SLOW END") == 1
        client.light_command(key=light.key, state=False)
        await waiter.wait_count("LIGHT OFF", 4)
        # Past the end of the delay the stopped sequence was waiting on
        await asyncio.sleep(1.2)
        assert waiter.count("SLOW END") == 1
        assert waiter.count("SLOW START") == 2

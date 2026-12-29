"""Integration test for thermostat actions that switch the thermostat away midway."""

from __future__ import annotations

import asyncio
from collections.abc import Callable

from aioesphomeapi import ClimateInfo, ClimateMode, SwitchInfo
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_thermostat_action_stops_itself(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A heat or humidify action that switches the thermostat away does not run its remaining steps."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        obstacle = require_entity(entities, "obstacle", SwitchInfo)
        thermostat = require_entity(entities, "test_thermostat", ClimateInfo)

        async def check(
            start: Callable[[], None],
            reset: Callable[[], None],
            stop_line: str,
            rest_line: str,
            rest_delay: float = 0.0,
        ) -> None:
            rest = waiter.count(rest_line)
            start()
            await waiter.wait_count(rest_line, rest + 1)
            stopped = waiter.count(stop_line)
            reset()
            await waiter.wait_count(stop_line, stopped + 1)
            client.switch_command(obstacle.key, True)
            start()
            await waiter.wait_count(stop_line, stopped + 2)
            # Past the point where a delayed last step would have run
            await asyncio.sleep(rest_delay)
            off = waiter.count("OBSTACLE OFF")
            client.switch_command(obstacle.key, False)
            await waiter.wait_count("OBSTACLE OFF", off + 1)
            assert waiter.count(rest_line) == rest + 1

        await check(
            lambda: client.climate_command(
                thermostat.key, mode=ClimateMode.HEAT, target_temperature=25.0
            ),
            lambda: client.climate_command(thermostat.key, mode=ClimateMode.OFF),
            "IDLE RAN",
            "HEAT REST",
            rest_delay=1.5,
        )
        await check(
            lambda: client.climate_command(thermostat.key, target_humidity=70.0),
            lambda: client.climate_command(thermostat.key, target_humidity=30.0),
            "HUMIDITY OFF RAN",
            "HUMIDIFY REST",
        )

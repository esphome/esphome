"""Integration test: leaving the drying action starts min_cooling_off_time.

Drying runs the compressor, and both the cooling and the drying action wait
for the cooling off timer. The off timer must therefore also start when the
thermostat leaves the drying action, or the compressor restarts after
min_idle_time instead of min_cooling_off_time.
"""

from __future__ import annotations

import asyncio

from aioesphomeapi import ClimateInfo, ClimateMode
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_thermostat_dry_cooling_off_time(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """DRY -> OFF -> COOL or DRY must wait for min_cooling_off_time."""
    waiter = LineWaiter()
    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        climate = require_entity(entities, "test_climate", ClimateInfo)

        dry = waiter.expect("dry_action")
        client.climate_command(climate.key, mode=ClimateMode.DRY)
        await waiter.wait(dry, msg="dry_action not seen after DRY mode")

        # Run longer than min_cooling_run_time (1 s), then switch off
        await asyncio.sleep(1.5)
        idle = waiter.expect("idle_action")
        client.climate_command(climate.key, mode=ClimateMode.OFF)
        await waiter.wait(idle, msg="idle_action not seen after OFF mode")

        # Stay off longer than min_idle_time (1 s) but far less than
        # min_cooling_off_time (300 s)
        await asyncio.sleep(2.0)

        cool = waiter.expect("cool_action")
        client.climate_command(climate.key, mode=ClimateMode.COOL)
        await asyncio.sleep(3.0)
        assert not cool.done(), "cool_action ran before min_cooling_off_time"
        cool.cancel()

        dry_again = waiter.expect("dry_action")
        client.climate_command(climate.key, mode=ClimateMode.DRY)
        await asyncio.sleep(3.0)
        assert not dry_again.done(), "dry_action ran before min_cooling_off_time"
        dry_again.cancel()

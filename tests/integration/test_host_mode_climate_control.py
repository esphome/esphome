"""Integration test for Host mode with climate."""

from __future__ import annotations

from collections.abc import Callable

import aioesphomeapi
from aioesphomeapi import ClimateAction, ClimateInfo, ClimateMode, EntityState
import pytest

from .state_utils import (
    StateWaiter,
    require_only_entity,
    subscribe_after_initial_states,
)
from .types import APIClientConnectedFactory, RunCompiledFunction

# Longer than min_idle_time (1 s), far shorter than min_cooling_off_time (20 s)
COOLING_OFF_WINDOW = 3.0


async def _assert_never(
    waiter: StateWaiter, predicate: Callable[[EntityState], bool], label: str
) -> None:
    try:
        await waiter.expect(predicate, timeout=COOLING_OFF_WINDOW, label=label)
    except TimeoutError:
        return
    raise AssertionError(f"{label} before min_cooling_off_time")


def _action(action: ClimateAction) -> Callable[[EntityState], bool]:
    return lambda s: isinstance(s, aioesphomeapi.ClimateState) and s.action == action


@pytest.mark.asyncio
async def test_host_mode_climate_control(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test climate mode control."""
    async with run_compiled(yaml_config), api_client_connected() as client:
        # Get entities and set up state synchronization
        entities, services = await client.list_entities_services()
        test_climate = require_only_entity(entities, ClimateInfo)
        assert test_climate.name == "Dual-mode Thermostat"

        # Wait for all initial states to be broadcast
        sub = await subscribe_after_initial_states(client, entities)

        # Adjust setpoints
        climate_seen = sub.waiter.expect(
            lambda s: (
                isinstance(s, aioesphomeapi.ClimateState)
                and s.mode == ClimateMode.HEAT
                and s.target_temperature_low == 21.5
                and s.target_temperature_high == 26.5
            ),
            label="Climate state",
        )
        client.climate_command(
            test_climate.key,
            mode=ClimateMode.HEAT,
            target_temperature_low=21.5,
            target_temperature_high=26.5,
        )

        climate_state = await climate_seen

        assert isinstance(climate_state, aioesphomeapi.ClimateState)
        assert climate_state.mode == ClimateMode.HEAT
        assert climate_state.target_temperature_low == 21.5
        assert climate_state.target_temperature_high == 26.5

        # Leaving drying starts min_cooling_off_time, which drying and cooling both wait for
        drying = sub.waiter.expect(_action(ClimateAction.DRYING), label="drying")
        client.climate_command(test_climate.key, mode=ClimateMode.DRY)
        await drying

        off = sub.waiter.expect(_action(ClimateAction.OFF), label="off")
        client.climate_command(test_climate.key, mode=ClimateMode.OFF)
        await off

        dry_again = _assert_never(
            sub.waiter, _action(ClimateAction.DRYING), "drying restarted"
        )
        client.climate_command(test_climate.key, mode=ClimateMode.DRY)
        await dry_again

        # 19 °C is below the 22 °C sensor, so cooling is needed but must still wait
        cool = _assert_never(
            sub.waiter, _action(ClimateAction.COOLING), "cooling started"
        )
        client.climate_command(
            test_climate.key, mode=ClimateMode.COOL, target_temperature_high=19.0
        )
        await cool

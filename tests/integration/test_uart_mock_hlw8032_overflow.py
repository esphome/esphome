"""HLW8032 State REG overflow handling: a non-power overflow keeps its power reading (mock UART)."""

from __future__ import annotations

import math

from aioesphomeapi import ButtonInfo
import pytest

from .state_utils import (
    SensorStateCollector,
    require_entity,
    subscribe_after_initial_states,
)
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

# Frame 1 (0xF8, voltage overflow, power bit clear) keeps its power; frame 2 (0xF2, power overflow) zeroes it
EXPECTED = {
    "voltage": [0.0, 230.0],
    "current": [0.0, 0.0],
    "power": [236.9, 0.0],
    "apparent_power": [0.0, 0.0],
    "power_factor": [math.nan, math.nan],
}


@pytest.mark.asyncio
async def test_uart_mock_hlw8032_overflow(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test that a voltage-overflow frame keeps its power and a power-overflow frame zeroes it."""
    collector = SensorStateCollector(list(EXPECTED))
    frames = len(EXPECTED["power"])

    async with (
        run_compiled(yaml_config),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        collector.build_key_mapping(entities)
        await subscribe_after_initial_states(
            client, entities, on_state=collector.on_state
        )
        done = collector.add_waiter(
            lambda: len(collector.sensor_states["power_factor"]) == frames
        )
        client.button_command(
            require_entity(entities, "start_scenario", ButtonInfo).key
        )
        await wait_or_fail(
            done,
            5.0,
            "Timeout waiting for all frames to be parsed",
            states=collector.sensor_states,
        )

    for name, expected in EXPECTED.items():
        assert collector.sensor_states[name] == pytest.approx(
            expected, rel=1e-3, nan_ok=True
        ), name

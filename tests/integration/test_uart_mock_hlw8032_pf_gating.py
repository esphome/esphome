"""HLW8032 power factor gating on a current-register refresh (mock UART)."""

from __future__ import annotations

from aioesphomeapi import ButtonInfo
import pytest

from .state_utils import (
    SensorStateCollector,
    require_entity,
    subscribe_after_initial_states,
)
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

# The current register is 1000 on frames 1 and 2 and 2000 on frame 3, so the power factor is published only on
# frames 1 and 3 (a fresh current), not on frame 2 where the current register is unchanged.
EXPECTED = {
    "voltage": [230.0, 230.0, 230.0],
    "current": [1.0, 1.0, 0.5],
    "power": [236.9, 183.2, 92.0],
    "apparent_power": [230.0, 230.0, 115.0],
    "power_factor": [1.0, 0.8],
}


@pytest.mark.asyncio
async def test_uart_mock_hlw8032_pf_gating(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test that the HLW8032 publishes the power factor only when the current register changes."""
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
        # power is published on every parsed frame; also require the expected power-factor count so the final
        # frame's conditional power-factor publish has arrived before the connection closes
        done = collector.add_waiter(
            lambda: (
                len(collector.sensor_states["power"]) == frames
                and len(collector.sensor_states["power_factor"])
                == len(EXPECTED["power_factor"])
            )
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

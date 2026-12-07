"""HLW8032 State REG overflow handling (mock UART): a non-power overflow keeps its power reading,
the overflow warning is logged once per state register value, and a clean frame clears the state."""

from __future__ import annotations

import math

from aioesphomeapi import ButtonInfo
import pytest

from .log_utils import LineWaiter
from .state_utils import (
    SensorStateCollector,
    require_entity,
    subscribe_after_initial_states,
)
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

# Frame 1 (0xF8, voltage overflow, power bit clear) keeps its power; frame 2 (0xF2, power overflow) zeroes it;
# frame 3 repeats 0xF2 to prove the warning is logged once per value; frame 4 returns to 0xF8 to prove a
# re-appearing value logs again; frame 5 (0x55, clean) clears the overflow state
EXPECTED = {
    "voltage": [0.0, 230.0, 230.0, 0.0, 230.0],
    "current": [0.0, 0.0, 0.0, 0.0, 1.0],
    "power": [236.9, 0.0, 0.0, 236.9, 236.9],
    "apparent_power": [0.0, 0.0, 0.0, 0.0, 230.0],
    "power_factor": [math.nan, math.nan, math.nan, math.nan, 1.0],
}


@pytest.mark.asyncio
async def test_uart_mock_hlw8032_overflow(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test that a voltage-overflow frame keeps its power, a power-overflow frame zeroes it, the overflow
    warning is logged once per state register value, and a clean frame clears the overflow state."""
    collector = SensorStateCollector(list(EXPECTED))
    waiter = LineWaiter()
    frames = len(EXPECTED["power"])

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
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
        # The cleared log is the last overflow-related line, so once it is captured every
        # overflow warning has been captured too
        await waiter.wait_count(
            "State REG overflow cleared",
            1,
            timeout=5.0,
            msg="overflow-cleared log not seen",
        )

    for name, expected in EXPECTED.items():
        assert collector.sensor_states[name] == pytest.approx(
            expected, rel=1e-3, nan_ok=True
        ), name
    # 0xF8 is logged twice (frames 1 and 4, the value re-appears); 0xF2 is logged once although sent
    # twice (frames 2 and 3); the clean frame (5) clears the overflow state
    assert waiter.count("State REG overflow (0xF8)") == 2
    assert waiter.count("State REG overflow (0xF2)") == 1
    assert waiter.count("State REG overflow cleared") == 1

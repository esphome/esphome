"""HLW8032 frame parsing, power factor clamp, 50 mA current gate and State REG overflow (mock UART)."""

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

# One value per parsed fixture frame: clamp after a false check byte, PF 0.8 after a bad checksum, no load, <50 mA,
# voltage overflow, power overflow twice, voltage overflow again, no power update, 0x5A in the payload, <50 mA after a
# frame that lost its state register. The power factor is published on a fresh current (frame 1) or on recovery from
# an unavailable measurement (frame 10), held while the current register is unchanged (frame 2), and while the current
# is not measurable is 1.0 with no load (frame 3) or NAN (frames 4-9, 11).
EXPECTED = {
    "voltage": [230.0] * 4 + [0.0, 230.0, 230.0, 0.0] + [230.0] * 3,
    "current": [1.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.858, 0.0],
    "power": [236.9, 184.0, 0.0, 5.0, 236.9, 0.0, 0.0, 236.9, 0.0, 184.0, 5.0],
    "apparent_power": [230.0, 230.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 197.34, 0.0],
    "power_factor": [1.0, 1.0] + [math.nan] * 6 + [184.0 / 197.34, math.nan],
}


@pytest.mark.asyncio
async def test_uart_mock_hlw8032(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test the HLW8032 PF clamp, 50 mA gate, and that each overflow state is logged once per change."""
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
        # apparent_power is published before the conditional power-factor update, so wait for both all
        # apparent-power frames and the expected power-factor count before closing the connection
        done = collector.add_waiter(
            lambda: (
                len(collector.sensor_states["apparent_power"]) == frames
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
    assert waiter.count("State REG overflow (0xF8)") == 2
    assert waiter.count("State REG overflow (0xF2)") == 1
    assert waiter.count("State REG overflow cleared") == 1

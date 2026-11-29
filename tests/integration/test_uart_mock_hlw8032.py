"""Integration test for the HLW8032 component with a mock UART.

Tests:
test_uart_mock_hlw8032:
  1. Power factor above 1 is clamped to 1.0 (resistive-load noise)
  2. A normal power factor (0.8) is reported unchanged
  3. No load: current is gated to 0 and the power factor is the ideal 1.0
  4. Sub-50 mA load: current is gated to 0 and the power factor is unavailable
  5. Regression: a power factor (0.6) is reported unchanged
  6. Power cycle exceeds range: power and current are 0 and the power factor is the ideal 1.0
  7. No power update: current is gated to 0 and the power factor is unavailable
"""

from __future__ import annotations

import asyncio
import math

from aioesphomeapi import ButtonInfo, EntityState, SensorState
import pytest

from .state_utils import (
    build_key_to_entity_mapping,
    require_entity,
    subscribe_after_initial_states,
)
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

SENSOR_NAMES = ["voltage", "current", "power", "apparent_power", "power_factor"]

# Expected (voltage, current, power, apparent_power, power_factor) per frame, in order
EXPECTED = [
    (230.0, 1.0, 236.9, 230.0, 1.0),  # PF 1.03 clamped to 1.0
    (230.0, 1.0, 184.0, 230.0, 0.8),  # normal load
    (230.0, 0.0, 0.0, 0.0, 1.0),  # no load
    (230.0, 0.0, 5.0, 0.0, math.nan),  # sub-50 mA, PF unavailable
    (230.0, 2.0, 276.0, 460.0, 0.6),  # regression
    (230.0, 0.0, 0.0, 0.0, 1.0),  # power cycle exceeds range, ideal PF
    (230.0, 0.0, 0.0, 0.0, math.nan),  # no power update, PF unavailable
]


@pytest.mark.asyncio
async def test_uart_mock_hlw8032(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test that the HLW8032 clamps a power factor above 1 and gates current below 50 mA."""
    latest: dict[str, float] = dict.fromkeys(SENSOR_NAMES, math.nan)
    snapshots: list[dict[str, float]] = []
    key_to_name: dict[int, str] = {}
    all_frames: asyncio.Future[None] | None = None

    def on_state(state: EntityState) -> None:
        if not isinstance(state, SensorState):
            return
        name = key_to_name.get(state.key)
        if name is None:
            return
        latest[name] = math.nan if state.missing_state else state.state
        if name == "power_factor":
            # power_factor is published last in each frame, so every sensor for
            # this frame has already been updated
            snapshots.append(dict(latest))
            if (
                len(snapshots) == len(EXPECTED)
                and all_frames is not None
                and not all_frames.done()
            ):
                all_frames.set_result(None)

    async with (
        run_compiled(yaml_config),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        key_to_name = build_key_to_entity_mapping(entities, SENSOR_NAMES)
        assert len(key_to_name) == len(SENSOR_NAMES), (
            f"Expected {len(SENSOR_NAMES)} sensors, found {sorted(key_to_name.values())}"
        )

        await subscribe_after_initial_states(client, entities, on_state=on_state)

        loop = asyncio.get_running_loop()
        all_frames = loop.create_future()

        # Start the UART mock scenario now that we're subscribed
        start_btn = require_entity(entities, "start_scenario", ButtonInfo)
        client.button_command(start_btn.key)

        await wait_or_fail(
            all_frames,
            15.0,
            "Timeout waiting for all frames to be parsed",
            snapshots=snapshots,
        )

    assert len(snapshots) == len(EXPECTED)
    for snapshot, (voltage, current, power, apparent, pf) in zip(
        snapshots, EXPECTED, strict=True
    ):
        assert snapshot["voltage"] == pytest.approx(voltage, rel=1e-3)
        assert snapshot["current"] == pytest.approx(current, rel=1e-3)
        assert snapshot["power"] == pytest.approx(power, rel=1e-3)
        assert snapshot["apparent_power"] == pytest.approx(apparent, rel=1e-3)
        if math.isnan(pf):
            assert math.isnan(snapshot["power_factor"]), (
                f"Expected power factor unavailable, got {snapshot['power_factor']}"
            )
        else:
            assert snapshot["power_factor"] == pytest.approx(pf, rel=1e-3)

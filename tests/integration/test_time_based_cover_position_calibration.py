"""Integration test for a time_based cover with a position calibration."""

from __future__ import annotations

import asyncio

from aioesphomeapi import CoverInfo, CoverOperation, CoverState, EntityState
import pytest

from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_time_based_cover_position_calibration(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Travel times follow the calibration both ways, with different open and close durations."""
    loop = asyncio.get_running_loop()
    stops: asyncio.Queue[float] = asyncio.Queue()

    def on_line(line: str) -> None:
        if "CALIBRATED_STOP" in line:
            stops.put_nowait(loop.time())

    async with (
        run_compiled(yaml_config, line_callback=on_line),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        calibrated = require_entity(entities, "calibrated_cover", CoverInfo, exact=True)
        first_state: asyncio.Future[CoverState] = loop.create_future()
        idle_states: asyncio.Queue[CoverState] = asyncio.Queue()

        def on_state(state: EntityState) -> None:
            if not isinstance(state, CoverState) or state.key != calibrated.key:
                return
            if not first_state.done():
                first_state.set_result(state)
            elif state.current_operation == CoverOperation.IDLE:
                idle_states.put_nowait(state)

        client.subscribe_states(on_state)

        async def move(position: float) -> tuple[float, CoverState]:
            """Send the cover to ``position``; return how long it ran and its state once stopped."""
            start = loop.time()
            client.cover_command(key=calibrated.key, position=position)
            stopped = await asyncio.wait_for(stops.get(), timeout=5.0)
            state = await asyncio.wait_for(idle_states.get(), timeout=2.0)
            return stopped - start, state

        # Start fully closed; the state saved by an earlier run may already be closed
        initial = await asyncio.wait_for(first_state, timeout=5.0)
        if initial.position != 0.0:
            _, state = await move(0.0)
            assert state.position == 0.0

        # Half of the 2 s opening reaches 20%; at a constant speed this would take 0.4 s
        elapsed, state = await move(0.2)
        assert elapsed == pytest.approx(1.0, abs=0.2)
        assert state.position == pytest.approx(0.2, abs=0.03)

        # The other half covers the remaining 80%; at a constant speed this would take 1.6 s
        elapsed, state = await move(1.0)
        assert elapsed == pytest.approx(1.0, abs=0.2)
        assert state.position == 1.0

        # Closing back to 20% takes half of the 1.5 s close duration; at a constant speed 1.2 s
        elapsed, state = await move(0.2)
        assert elapsed == pytest.approx(0.75, abs=0.2)
        assert state.position == pytest.approx(0.2, abs=0.03)

        # And the last half reaches exactly closed
        elapsed, state = await move(0.0)
        assert elapsed == pytest.approx(0.75, abs=0.2)
        assert state.position == 0.0

"""Integration test that every way a feedback cover starts moving wakes its idle loop."""

from __future__ import annotations

import asyncio
from collections.abc import Awaitable

from aioesphomeapi import (
    BinarySensorInfo,
    BinarySensorState,
    CoverInfo,
    CoverOperation,
    CoverState,
    EntityState,
    SwitchInfo,
)
import pytest

from .log_utils import LineWaiter
from .state_utils import StateWaiter, require_entity, subscribe_after_initial_states
from .types import APIClientConnectedFactory, RunCompiledFunction


def _expect_idle(waiter: StateWaiter, cover: CoverInfo) -> Awaitable[EntityState]:
    return waiter.expect(
        lambda s: (
            isinstance(s, CoverState)
            and s.key == cover.key
            and s.current_operation == CoverOperation.IDLE
        ),
        label=f"{cover.name} IDLE",
    )


@pytest.mark.asyncio
async def test_feedback_cover_loop_wake(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test that target position, max_duration and movement sensors still work with the loop idled.

    The movement checks also pass on dev; the loop idle checks on the time cover need disable_loop().
    """
    lines = LineWaiter()
    max_stopped = lines.expect("Max duration reached")
    async with (
        run_compiled(yaml_config, line_callback=lines.callback),
        api_client_connected() as client,
    ):
        sensor_states: list[CoverState] = []
        entities, _ = await client.list_entities_services()
        time_cover = require_entity(entities, "time_cover", CoverInfo)
        max_cover = require_entity(entities, "max_duration_cover", CoverInfo)
        sensor_cover = require_entity(entities, "sensor_cover", CoverInfo)
        endstop_cover = require_entity(entities, "endstop_cover", CoverInfo)
        obstacle_cover = require_entity(entities, "obstacle_cover", CoverInfo)
        loop_idle = require_entity(entities, "time_cover_loop_idle", BinarySensorInfo)
        endstop_loop_idle = require_entity(
            entities, "endstop_cover_loop_idle", BinarySensorInfo
        )
        endstop_states: list[CoverState] = []

        def on_state(state: EntityState) -> None:
            if isinstance(state, CoverState) and state.key == sensor_cover.key:
                sensor_states.append(state)
            if isinstance(state, CoverState) and state.key == endstop_cover.key:
                endstop_states.append(state)

        sub = await subscribe_after_initial_states(client, entities, on_state=on_state)
        waiter = sub.waiter

        # Positions are restored from the previous run, so pick targets away from them
        start = sub.initial_states[time_cover.key].position
        target = 0.2 if start >= 0.5 else 0.8

        def _expect_loop_idle(
            idle: bool, sensor: BinarySensorInfo = loop_idle
        ) -> Awaitable[EntityState]:
            return waiter.expect(
                lambda s: (
                    isinstance(s, BinarySensorState)
                    and s.key == sensor.key
                    and s.state == idle
                ),
                label=f"{sensor.name} idle={idle}",
            )

        # A parked cover has its loop turned off (new with this change; fails on dev)
        assert sub.initial_states[loop_idle.key].state is True

        # Only loop() stops a time-only cover at its target
        busy = _expect_loop_idle(False)
        done = _expect_idle(waiter, time_cover)
        client.cover_command(key=time_cover.key, position=target)
        await busy
        parked = _expect_loop_idle(True)
        state = await done
        assert state.position == pytest.approx(target, abs=0.05)
        await parked

        # Stop mid move, then a new command must move it again and stop at the target
        stopped = _expect_idle(waiter, time_cover)
        client.cover_command(key=time_cover.key, position=start)
        await asyncio.sleep(0.3)
        client.cover_command(key=time_cover.key, stop=True)
        mid = (await stopped).position
        assert mid != pytest.approx(target, abs=0.05)
        done = _expect_idle(waiter, time_cover)
        client.cover_command(key=time_cover.key, position=target)
        state = await done
        assert state.position == pytest.approx(target, abs=0.05)

        # 1s max_duration against a 3s travel
        max_start = sub.initial_states[max_cover.key].position
        max_target = 0.0 if max_start >= 0.5 else 1.0
        done = _expect_idle(waiter, max_cover)
        client.cover_command(key=max_cover.key, position=max_target)
        state = await done
        await asyncio.wait_for(max_stopped, 1.0)
        assert abs(state.position - max_start) == pytest.approx(1 / 3, abs=0.1)

        # Moved by the movement sensor alone, no command
        sensor_start = sub.initial_states[sensor_cover.key].position
        switch_name = "external_close" if sensor_start >= 0.5 else "external_open"
        switch = require_entity(entities, switch_name, SwitchInfo)
        sensor_states.clear()
        client.switch_command(switch.key, True)
        await asyncio.sleep(1.2)
        settled = _expect_idle(waiter, sensor_cover)
        client.switch_command(switch.key, False)
        await settled
        moving = {
            round(s.position, 3)
            for s in sensor_states
            if s.current_operation != CoverOperation.IDLE
        }
        # One state from the sensor callback, the rest are loop() updates every 200ms
        assert len(moving) >= 4, sensor_states

        # An endstop without movement sensors stops the cover once and idles its loop
        endstop_start = sub.initial_states[endstop_cover.key].position
        opening = endstop_start < 0.5
        endstop_switch = require_entity(
            entities,
            "open_endstop" if opening else "close_endstop",
            SwitchInfo,
        )
        busy = _expect_loop_idle(False, endstop_loop_idle)
        if opening:
            client.cover_command(key=endstop_cover.key, position=1.0)
        else:
            client.cover_command(key=endstop_cover.key, position=0.0)
        await busy
        await asyncio.sleep(0.5)
        endstop_states.clear()
        done = _expect_idle(waiter, endstop_cover)
        parked = _expect_loop_idle(True, endstop_loop_idle)
        client.switch_command(endstop_switch.key, True)
        state = await done
        assert state.position == (1.0 if opening else 0.0)
        await parked
        await asyncio.sleep(0.3)
        assert [s.current_operation for s in endstop_states] == [CoverOperation.IDLE]
        assert lines.count("endstop_cover stop") == 1
        client.switch_command(endstop_switch.key, False)

        # An obstacle stops the cover and rolls it back 20% in both directions
        obstacle_pos = sub.initial_states[obstacle_cover.key].position
        for opening in (obstacle_pos < 0.5, obstacle_pos >= 0.5):
            obstacle_switch = require_entity(
                entities,
                "open_obstacle" if opening else "close_obstacle",
                SwitchInfo,
            )
            client.cover_command(
                key=obstacle_cover.key, position=1.0 if opening else 0.0
            )
            await asyncio.sleep(0.6)
            stopped = _expect_idle(waiter, obstacle_cover)
            client.switch_command(obstacle_switch.key, True)
            hit = (await stopped).position
            rolled_back = _expect_idle(waiter, obstacle_cover)
            obstacle_pos = (await rolled_back).position
            expected = hit - 0.2 if opening else hit + 0.2
            assert obstacle_pos == pytest.approx(expected, abs=0.05)
            client.switch_command(obstacle_switch.key, False)

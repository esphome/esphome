"""An LVGL binary sensor's initial state reaches its automations with trigger_on_initial_state."""

from __future__ import annotations

import pytest

from .log_utils import LineWaiter
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_lvgl_binary_sensor_initial_state(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    waiter = LineWaiter()
    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        await client.device_info()
        await waiter.wait_for("INITIAL on_state x=1")
        await waiter.wait_for("INITIAL on_press")
        await waiter.wait_for("BOOT DONE")
        assert not any("QUIET on_state" in line for line in waiter.lines)
        # Published once by first_sensor's automation; its own initial publish does not repeat it
        second = [line for line in waiter.lines if "SECOND on_state" in line]
        assert len(second) == 1, second
        assert "SECOND on_state x=1" in second[0]

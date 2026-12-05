"""LVGL startup events reach the automations of the entities they press or publish."""

from __future__ import annotations

import pytest

from .log_utils import LineWaiter
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_lvgl_startup_events(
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
        # The text's initial publish, through its on_value
        await waiter.wait_for("TEXT on_press")
        await waiter.wait_for("TEXT BINARY on_press")
        # The encoder's initial_focus, through the widget's on_focus
        await waiter.wait_for("FOCUS on_press")
        await waiter.wait_for("FOCUS BINARY on_press")
        # The binary sensor's initial state, through its on_press
        await waiter.wait_for("SENSOR on_press")
        await waiter.wait_for("BOOT DONE")

"""Integration test for focus actions that change the page or a msgbox while an update moves the inputs.

Such an action does not start an update of its own. The update that runs it moves the layer widgets and the
inputs again until nothing changes. It uses the nest_lvgl instance of the pages fixture.
"""

from __future__ import annotations

import pytest

from .lvgl_input_utils import booted_device
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
@pytest.mark.shared_yaml("lvgl_input_groups_pages")
async def test_lvgl_input_groups_nested_changes(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """The inputs and the layer widgets end up where the last focus action left the display."""
    async with booted_device(
        yaml_config, run_compiled, api_client_connected, ("nest",), prefix="nest_"
    ) as device:
        await device.run("report", page=0, encoder="page_a_button")

        # A focus action shows a msgbox while the inputs move to page B
        await device.run("show_page_b", page=1, encoder="msgbox_ok")
        await device.run("hide_msgbox", page=1, encoder="page_b_button")

        # A focus action shows page D while the inputs move to page C, and the layer widget follows to page D
        await device.run("show_page_c", page=3, encoder="page_d_button")
        await device.move("encoder_right", "encoder", "top_button", "page_d_button")

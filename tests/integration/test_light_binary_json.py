"""The light JSON of the web server and MQTT in a build with only on/off lights."""

from __future__ import annotations

import re

import pytest

from .log_utils import LineWaiter
from .types import RunCompiledFunction

JSON_PATTERN = re.compile(r"JSON (\{.*\}) -> (\{.*\})")


@pytest.mark.asyncio
async def test_light_binary_json(
    yaml_config: str, run_compiled: RunCompiledFunction
) -> None:
    """The state is read and written; other values change nothing, except zero brightness."""
    waiter = LineWaiter()
    async with run_compiled(yaml_config, line_callback=waiter.callback):
        await waiter.wait_count(JSON_PATTERN, 7)
    states = [
        match.group(2) for line in waiter.lines if (match := JSON_PATTERN.search(line))
    ]

    on = '{"color_mode":"onoff","state":"ON","color":{}}'
    off = '{"color_mode":"onoff","state":"OFF","color":{}}'
    assert states == [off, off, on, on, off, on, off]

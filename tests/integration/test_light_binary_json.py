"""The light JSON of the web server and MQTT in a build with only on/off lights."""

from __future__ import annotations

import asyncio
import re

import pytest

from .types import RunCompiledFunction

JSON_PATTERN = re.compile(r"JSON (\{.*\}) -> (\{.*\})")


@pytest.mark.asyncio
async def test_light_binary_json(
    yaml_config: str, run_compiled: RunCompiledFunction
) -> None:
    """The state is read and written; other values change nothing, except zero brightness."""
    states: list[str] = []
    done = asyncio.Event()

    def on_line(line: str) -> None:
        if match := JSON_PATTERN.search(line):
            states.append(match.group(2))
            if len(states) == 7:
                done.set()

    async with run_compiled(yaml_config, line_callback=on_line):
        await asyncio.wait_for(done.wait(), 10.0)

    on = '{"color_mode":"onoff","state":"ON","color":{}}'
    off = '{"color_mode":"onoff","state":"OFF","color":{}}'
    assert states == [off, off, on, on, off, on, off]

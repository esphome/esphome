"""A timeout set in update() must fire on time when the loop interval is raised."""

from __future__ import annotations

import re

import pytest

from .conftest import run_binary
from .log_utils import LineWaiter
from .types import CompileFunction, ConfigWriter

RESULT_RE = re.compile(r"POLLING_UPDATE_TIMEOUT elapsed=(\d+)")
SAMPLES = 4


@pytest.mark.asyncio
async def test_polling_update_timeout_flush(
    yaml_config: str,
    write_yaml_config: ConfigWriter,
    compile_esphome: CompileFunction,
) -> None:
    config_path = await write_yaml_config(yaml_config)
    binary_path = await compile_esphome(config_path)

    waiter = LineWaiter()

    async with run_binary(binary_path, line_callback=waiter.callback):
        await waiter.wait_count(
            RESULT_RE,
            SAMPLES,
            timeout=30.0,
            msg="timeouts set in update() did not all fire",
        )

    elapsed = [
        int(match[1]) for line in waiter.lines if (match := RESULT_RE.search(line))
    ]
    # On time is about 10ms; a missed flush waits for the next poll or loop phase, seconds later
    assert max(elapsed) < 500, (
        f"10ms timeouts set in update() fired late under a 5s loop interval: {elapsed}"
    )

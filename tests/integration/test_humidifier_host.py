"""Run the humidifier host assertions that need a real application."""

from __future__ import annotations

import asyncio

import pytest

from .conftest import run_binary
from .types import CompileFunction, ConfigWriter
from .wait_utils import wait_or_fail

SUCCESS_MARKER = "HOST_ASSERTIONS_PASSED"
FAILURE_MARKER = "CHECK failed"


@pytest.mark.asyncio
async def test_humidifier_host(
    yaml_config: str,
    write_yaml_config: ConfigWriter,
    compile_esphome: CompileFunction,
) -> None:
    """Compile and run the host fixture; its on_boot assertions must pass."""
    config_path = await write_yaml_config(yaml_config)
    binary_path = await compile_esphome(config_path)

    loop = asyncio.get_running_loop()
    result: asyncio.Future[str] = loop.create_future()

    def on_line(line: str) -> None:
        if not result.done() and (SUCCESS_MARKER in line or FAILURE_MARKER in line):
            result.set_result(line)

    async with run_binary(binary_path, line_callback=on_line):
        line = await wait_or_fail(
            result, 10.0, f"Humidifier host assertions did not reach {SUCCESS_MARKER!r}"
        )
    assert SUCCESS_MARKER in line, line

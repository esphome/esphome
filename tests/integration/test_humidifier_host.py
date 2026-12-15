"""Run the humidifier host assertions that the component build test only compiles."""

from __future__ import annotations

import asyncio
import subprocess

import pytest

from .types import CompileFunction, ConfigWriter

SUCCESS_MARKER = "HOST_ASSERTIONS_PASSED"


@pytest.mark.asyncio
async def test_humidifier_host(
    yaml_config: str,
    write_yaml_config: ConfigWriter,
    compile_esphome: CompileFunction,
) -> None:
    """Compile and run the standalone host fixture; its on_boot assertions must pass."""
    config_path = await write_yaml_config(yaml_config)
    binary_path = await compile_esphome(config_path)

    result = await asyncio.to_thread(
        subprocess.run,
        [str(binary_path)],
        capture_output=True,
        text=True,
        timeout=30,
        check=False,
    )
    output = result.stdout + result.stderr
    assert result.returncode == 0, (
        f"Humidifier host assertions failed with exit code {result.returncode}:\n"
        f"{output}"
    )
    assert SUCCESS_MARKER in output, (
        f"Humidifier host assertions did not reach {SUCCESS_MARKER!r}:\n{output}"
    )

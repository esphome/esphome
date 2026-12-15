"""Run the humidifier host assertions that the component build test only compiles."""

from __future__ import annotations

import asyncio
from pathlib import Path
import subprocess

import pytest

from .conftest import REPO_ROOT
from .types import CompileFunction

HOST_TEST_YAML = REPO_ROOT / "tests/components/humidifier/test.host.yaml"
SUCCESS_MARKER = "HOST_ASSERTIONS_PASSED"


@pytest.mark.asyncio
async def test_humidifier_host_assertions(compile_esphome: CompileFunction) -> None:
    """Compile and run the standalone host fixture; its on_boot assertions must pass."""
    binary_path = await compile_esphome(HOST_TEST_YAML)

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

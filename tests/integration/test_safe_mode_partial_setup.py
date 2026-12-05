"""Safe mode sets up only the components registered before the safe mode check.

The components registered after ``safe_mode`` are never constructed when safe mode
is entered, so ``App.setup()``, dump_config and the loop must not touch them.
"""

from __future__ import annotations

import asyncio

import pytest

from .conftest import run_binary
from .host_prefs import clear_host_prefs, force_safe_mode
from .log_utils import LineWaiter
from .types import CompileFunction, ConfigWriter
from .wait_utils import wait_or_fail

DEVICE_NAME = "safe-mode-partial"


@pytest.mark.asyncio
async def test_safe_mode_partial_setup(
    yaml_config: str,
    write_yaml_config: ConfigWriter,
    compile_esphome: CompileFunction,
) -> None:
    config_path = await write_yaml_config(yaml_config)
    binary_path = await compile_esphome(config_path)
    force_safe_mode(DEVICE_NAME)

    try:
        waiter = LineWaiter()
        async with run_binary(binary_path, line_callback=waiter.callback) as (
            process,
            lines,
        ):
            await wait_or_fail(
                waiter.wait_for("SAFE MODE IS ACTIVE", timeout=15.0),
                15.0,
                "Safe mode was not entered, or App.setup() crashed on an unconstructed component",
            )
            # dump_config of the components set up before the safe mode check
            await wait_or_fail(
                waiter.wait_for("Safe Mode:", timeout=10.0),
                10.0,
                "safe_mode dump_config did not run",
            )
            await asyncio.sleep(2.0)
            assert process.returncode is None, "Device crashed in safe mode"
            output = "\n".join(lines)
            assert "Late sensor" not in output
            assert "late interval ran" not in output
    finally:
        clear_host_prefs(DEVICE_NAME)

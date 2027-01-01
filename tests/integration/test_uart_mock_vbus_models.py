"""Decode synthetic P1 packets with the generated DeltaSol listeners."""

import pytest

from .log_utils import LineWaiter
from .types import RunCompiledFunction


@pytest.mark.asyncio
async def test_uart_mock_vbus_models(
    yaml_config: str, run_compiled: RunCompiledFunction
) -> None:
    """Preserve the previous listeners' heat readings and callback order."""
    # The low and high words are 1 and 2. Three-word counters also carry 3 MWh.
    # BS 2009 follows ESPHome's existing Wh + kWh interpretation.
    expected = {
        "BSPlus": 3_002_001,
        "BS2009": 2_001,
        "BS2": 3_002_001,
        "C": 3_002_001,
        "CS2": 131_073,
        "CS4": 131_073,
        "CSPlus": 131_073,
    }
    waiter = LineWaiter()
    async with run_compiled(yaml_config, line_callback=waiter.callback):
        for model, wh in expected.items():
            line = await waiter.wait_for("[vbus.heat:", f"{model}=")
            assert f"{model}={wh} Wh" in line
        await waiter.wait_for_each(
            "probe4=1",
            "heat before time=3002001",
            "T5 before pump=-12.3 at 42",
            "CSPlus T5=20.0 at 10",
            "CSPlus T5=25.0 at 20",
        )

"""Pin the output of the binary sensor delay and lambda filters for one input sequence.

The source goes ON, OFF after 30 ms and ON after another 30 ms. Once all delays ended it goes OFF and, after 250 ms,
ON. Once all delays ended again it goes OFF.
"""

from __future__ import annotations

import re

import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction

OUT_PATTERN = re.compile(r"OUT (\w+)=(ON|OFF) @(\d+)")
EDGE_PATTERN = re.compile(r"EDGE (\d) @(\d+)")
MARK_PATTERN = re.compile(r"MARK (\d)\+(\d+)")

EXPECTED: dict[str, list[str]] = {
    # Short pulses are swallowed; each edge lands 100 ms late
    "on_off_single": ["ON", "OFF", "ON", "OFF"],
    # The 300 ms off delay outlasts the 250 ms OFF between, so only the last OFF shows
    "on_off_split": ["ON", "OFF"],
    "on_off_lambda": ["ON", "OFF"],
    # The delay lambda reads the binary sensor with id `x` (ON, so 100 ms), not the filter input
    "on_off_id_x": ["ON", "OFF", "ON", "OFF"],
    "delayed_on": ["OFF", "ON", "OFF", "ON", "OFF"],
    "delayed_on_lambda": ["OFF", "ON", "OFF", "ON", "OFF"],
    "delayed_off": ["ON", "OFF", "ON", "OFF"],
    # The lambda inverts and drops its second value; repeats do not reach the sensor
    "lambda_filter": ["OFF", "ON", "OFF", "ON"],
}

# For each output: the source edge (0 to 5) it follows and the delay in ms after that edge
TIMING: dict[str, list[tuple[int, int]]] = {
    "on_off_single": [(2, 100), (3, 100), (4, 100), (5, 100)],
    "on_off_split": [(2, 100), (5, 300)],
    "on_off_lambda": [(2, 100), (5, 300)],
    "on_off_id_x": [(2, 100), (3, 100), (4, 100), (5, 100)],
    "delayed_on": [(1, 0), (2, 100), (3, 0), (4, 100), (5, 0)],
    "delayed_on_lambda": [(1, 0), (2, 100), (3, 0), (4, 100), (5, 0)],
    "delayed_off": [(0, 0), (3, 100), (4, 0), (5, 100)],
    "lambda_filter": [(0, 0), (3, 0), (4, 0), (5, 0)],
}


@pytest.mark.asyncio
async def test_binary_sensor_delay_filters(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Each copy sensor runs one filter over the same timed inputs; every output is logged in order."""
    waiter = LineWaiter()
    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        done = waiter.expect("FILTERS DONE")
        client.button_command(require_entity(entities, "run_filters").key)
        await waiter.wait(done, timeout=5.0)

    edges: list[int] = []
    outputs: dict[str, list[str]] = {name: [] for name in EXPECTED}
    # Position in the log and time of each output
    seen: dict[str, list[tuple[int, int]]] = {name: [] for name in EXPECTED}
    marks: dict[tuple[int, int], int] = {}
    for position, line in enumerate(waiter.lines):
        if (match := OUT_PATTERN.search(line)) is not None:
            outputs[match.group(1)].append(match.group(2))
            seen[match.group(1)].append((position, int(match.group(3))))
        elif (match := EDGE_PATTERN.search(line)) is not None:
            edges.append(int(match.group(2)))
        elif (match := MARK_PATTERN.search(line)) is not None:
            marks[int(match.group(1)), int(match.group(2))] = position
    assert len(edges) == 6, edges
    assert outputs == EXPECTED
    for name, timing in TIMING.items():
        for (position, at), (edge, delay) in zip(seen[name], timing, strict=True):
            assert at >= edges[edge] + delay, (name, edge, "early")
            # A marker waits in the same scheduler, so a slow machine delays both and the order stays
            assert position < marks[edge, delay], (name, edge, "late")

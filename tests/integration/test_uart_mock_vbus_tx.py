"""Optional TX waits for a valid grant, releases once and retains P1 reception."""

import asyncio

from aioesphomeapi import ButtonInfo
import pytest

from .state_utils import find_entity
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_uart_mock_vbus_tx(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setenv("ESPHOME_PCH_ENABLE", "0")
    events: list[str] = []
    readings: list[str] = []
    rejected: list[str] = []
    replies: list[str] = []
    received = asyncio.Event()

    def on_line(line: str) -> None:
        if "P2 checksum failed" in line:
            events.append("invalid grant")
        if "Injecting valid grant" in line:
            events.append("valid grant")
        if "[vbus.tx_test:" in line:
            events.append("tx")
        if "[vbus.rx_test:" in line and "P1=1" in line:
            readings.append(line)
            received.set()
        if "[vbus.reject_test:" in line and "busy" in line:
            rejected.append(line)
        if "[vbus.reply_test:" in line:
            replies.append(line)

    async with (
        run_compiled(yaml_config, line_callback=on_line),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        start = find_entity(entities, "start_scenario", ButtonInfo)
        assert start is not None
        client.button_command(start.key)
        await asyncio.wait_for(received.wait(), timeout=5.0)
        assert len(rejected) == 1
        assert len(replies) == 1
        assert "source=2211 id=2 value=123" in replies[0]
        assert len(readings) == 1
        assert events == ["invalid grant", "valid grant", "tx", "tx"]

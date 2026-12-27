"""Keyless connections are closed when the provisioning window closes.

The device asks each client to disconnect; a client that ignores the request
is closed by the device anyway, and a client that connects afterwards is turned
away the same way.
"""

from __future__ import annotations

import asyncio

from aioesphomeapi import api_pb2
import pytest

from .raw_api_client import MESSAGE_TYPE_OF, RawApiClient
from .types import RunCompiledFunction

DISCONNECT_REQUEST = MESSAGE_TYPE_OF[api_pb2.DisconnectRequest]
PROVISIONING_CLOSED = api_pb2.DISCONNECT_REASON_PROVISIONING_CLOSED


@pytest.mark.asyncio
async def test_api_provisioning_window_close(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    unused_tcp_port: int,
) -> None:
    window_closed = asyncio.Event()

    def on_line(line: str) -> None:
        if "Window expired" in line:
            window_closed.set()

    async with run_compiled(yaml_config, line_callback=on_line):
        # Connected while the window is open; never answers the disconnect request
        async with RawApiClient(unused_tcp_port) as client:
            await client.connect()
            await asyncio.wait_for(window_closed.wait(), timeout=15)
            request = api_pb2.DisconnectRequest()
            request.ParseFromString(await client.read_frame(DISCONNECT_REQUEST))
            assert request.reason == PROVISIONING_CLOSED
            await client.read_until_closed(timeout=5)

        # A client connecting after the window closed is refused and closed too
        async with RawApiClient(unused_tcp_port) as client:
            await client.connect()
            request = api_pb2.DisconnectRequest()
            request.ParseFromString(await client.read_frame(DISCONNECT_REQUEST))
            assert request.reason == PROVISIONING_CLOSED
            await client.read_until_closed(timeout=5)

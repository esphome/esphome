"""A ping that arrives while the device's send buffer is full is answered once it drains.

A voice assistant streaming audio keeps the overflow buffer full, and Home
Assistant pings a device when it sees its mDNS announcement again. The device
must answer the ping once it can send, not close the connection.
"""

from __future__ import annotations

import asyncio
import sys

from aioesphomeapi import api_pb2
import pytest

from .log_utils import LineWaiter
from .raw_api_client import (
    MESSAGE_TYPE_OF,
    RECV_BUFFER_SIZE,
    SNDBUF_PIN_LOG,
    RawApiClient,
    pin_server_sndbuf,
)
from .types import RunCompiledFunction

PING_RESPONSE = MESSAGE_TYPE_OF[api_pb2.PingResponse]
SERVICES_RESPONSE = MESSAGE_TYPE_OF[api_pb2.ListEntitiesServicesResponse]
LIST_DONE_RESPONSE = MESSAGE_TYPE_OF[api_pb2.ListEntitiesDoneResponse]


@pytest.mark.skipif(
    sys.platform != "linux",
    reason="other kernels grow loopback buffers past the pinned size, so the pipe never fills",
)
@pytest.mark.asyncio
async def test_api_ping_backpressure(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    unused_tcp_port: int,
) -> None:
    """The device answers a ping received with its send buffer full and keeps the connection."""
    config = pin_server_sndbuf(yaml_config)

    waiter = LineWaiter()
    async with run_compiled(config, line_callback=waiter.callback):
        await waiter.wait_for(SNDBUF_PIN_LOG, timeout=10)

        async with RawApiClient(
            unused_tcp_port, recv_buffer_size=RECV_BUFFER_SIZE
        ) as client:
            await client.connect(client_info="ping-backpressure-client")
            await client.send_message(api_pb2.ListEntitiesRequest())
            await client.read_until_frame(LIST_DONE_RESPONSE)
            (action_payload,) = client.frames(SERVICES_RESPONSE)
            action_key = api_pb2.ListEntitiesServicesResponse.FromString(
                action_payload
            ).key
            await client.send_message(
                api_pb2.SubscribeLogsRequest(level=api_pb2.LOG_LEVEL_DEBUG)
            )

            # The client stops reading here, so the device console tells when the pipe is full
            await client.send_message(api_pb2.ExecuteServiceRequest(key=action_key))
            await waiter.wait_for("pipe full", timeout=10)
            assert not any("fill timed out" in line for line in waiter.lines), (
                "the client's receive window never closed while the overflow buffer held data"
            )

            await client.send_message(api_pb2.PingRequest())
            # Let the device read the ping while the pipe is still blocked
            await asyncio.sleep(0.5)

            # The client reads again: the answer arrives once the pipe drains
            await client.read_until_frame(PING_RESPONSE, timeout=5)

            # The connection is still up: a second ping, with room to send, is answered too
            await client.send_message(api_pb2.PingRequest())
            await client.read_until_frame(PING_RESPONSE, timeout=5, count=2)

"""Only Hello, Ping and Disconnect are handled before the Hello exchange completes."""

from __future__ import annotations

from aioesphomeapi import api_pb2
from google.protobuf import message
import pytest

from .raw_api_client import MESSAGE_TYPE_OF, RawApiClient
from .types import RunCompiledFunction

DEVICE_INFO_RESPONSE = MESSAGE_TYPE_OF[api_pb2.DeviceInfoResponse]


@pytest.mark.asyncio
async def test_api_auth_gate(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    unused_tcp_port: int,
) -> None:
    async with run_compiled(yaml_config):
        # Ping and Disconnect are answered before Hello
        async with RawApiClient(unused_tcp_port) as client:
            await client.open()
            await client.send_message(api_pb2.PingRequest())
            await client.read_until_frame(MESSAGE_TYPE_OF[api_pb2.PingResponse])
            await client.send_message(api_pb2.DisconnectRequest())
            await client.read_until_frame(MESSAGE_TYPE_OF[api_pb2.DisconnectResponse])

        # Any other request before Hello closes the connection without a reply
        refused: tuple[message.Message, ...] = (
            api_pb2.DeviceInfoRequest(),
            api_pb2.ListEntitiesRequest(),
        )
        for request in refused:
            async with RawApiClient(unused_tcp_port) as client:
                await client.open()
                await client.send_message(request)
                await client.read_until_closed()
                assert not client.frame_counts, (
                    f"{type(request).__name__} before Hello got {client.frame_counts}"
                )

        # After Hello the same requests are served on one connection
        async with RawApiClient(unused_tcp_port) as client:
            await client.connect()
            await client.send_message(api_pb2.DeviceInfoRequest())
            await client.read_until_frame(DEVICE_INFO_RESPONSE)
            await client.send_message(api_pb2.ListEntitiesRequest())
            await client.read_until_frame(
                MESSAGE_TYPE_OF[api_pb2.ListEntitiesDoneResponse]
            )

"""A Home Assistant action a subscribed client cannot take runs on_error.

The client is subscribed to actions but stops reading, so the request cannot
be queued. The action must run on_error with "Not sent" on the next loop pass, the
connection must stay up, and a reply for the dropped call id must not reach
the action.
"""

from __future__ import annotations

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

SERVICES_RESPONSE = MESSAGE_TYPE_OF[api_pb2.ListEntitiesServicesResponse]
LIST_DONE_RESPONSE = MESSAGE_TYPE_OF[api_pb2.ListEntitiesDoneResponse]
ACTION_REQUEST = MESSAGE_TYPE_OF[api_pb2.HomeassistantActionRequest]
BLOCKED_FAILED = "Blocked action failed: Not sent"
# The first action that waits for a response gets call id 1
BLOCKED_CALL_ID = 1


@pytest.mark.skipif(
    sys.platform != "linux",
    reason="other kernels grow loopback buffers past the pinned size, so the pipe never fills",
)
@pytest.mark.asyncio
async def test_api_homeassistant_action_backpressure(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    unused_tcp_port: int,
) -> None:
    """A request the subscribed client could not take runs on_error, and its id is forgotten."""
    config = pin_server_sndbuf(yaml_config)

    waiter = LineWaiter()
    async with run_compiled(config, line_callback=waiter.callback):
        await waiter.wait_for(SNDBUF_PIN_LOG, timeout=10)

        async with RawApiClient(
            unused_tcp_port, recv_buffer_size=RECV_BUFFER_SIZE
        ) as client:
            await client.connect(client_info="ha-action-backpressure-client")
            await client.send_message(api_pb2.ListEntitiesRequest())
            await client.read_until_frame(LIST_DONE_RESPONSE)
            keys = {
                action.name: action.key
                for action in (
                    api_pb2.ListEntitiesServicesResponse.FromString(payload)
                    for payload in client.frames(SERVICES_RESPONSE)
                )
            }
            await client.send_message(
                api_pb2.SubscribeLogsRequest(level=api_pb2.LOG_LEVEL_DEBUG)
            )
            await client.send_message(api_pb2.SubscribeHomeassistantServicesRequest())

            # The client stops reading here
            await client.send_message(
                api_pb2.ExecuteServiceRequest(key=keys["fill_then_send"])
            )
            await waiter.wait_for(BLOCKED_FAILED, timeout=10)
            assert not any("fill timed out" in line for line in waiter.lines), (
                "the client's receive window never closed"
            )

            # The client reads again on the same connection; a reply for the dropped id does nothing
            await client.send_message(
                api_pb2.HomeassistantActionResponse(
                    call_id=BLOCKED_CALL_ID, success=True
                )
            )
            await client.send_message(
                api_pb2.ExecuteServiceRequest(key=keys["send_again"])
            )
            request = api_pb2.HomeassistantActionRequest.FromString(
                await client.read_frame(ACTION_REQUEST)
            )
            assert request.service == "test.second_action"
            assert request.call_id != BLOCKED_CALL_ID
            await client.send_message(
                api_pb2.HomeassistantActionResponse(
                    call_id=request.call_id, success=True
                )
            )
            await waiter.wait_for("Second action succeeded", timeout=10)

            assert waiter.count("Blocked action") == 1

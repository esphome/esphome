"""A component's hold on a serial proxy port against real API subscribers.

The host unit tests cannot build a live APIConnection, so the transitions that
look at the subscriber's connection are covered here: a live client blocks a
hold, and a dead one is dropped together with its session's mode.
"""

from __future__ import annotations

from aioesphomeapi import api_pb2
import pytest

from .log_utils import LineWaiter
from .raw_api_client import MESSAGE_TYPE_OF, RawApiClient
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction

RESPONSE = MESSAGE_TYPE_OF[api_pb2.SerialProxyRequestResponse]


async def _subscribe(client: RawApiClient) -> int:
    """Subscribe to the proxy and return the status the device answers."""
    request = api_pb2.SerialProxyRequest()
    request.type = api_pb2.SERIAL_PROXY_REQUEST_TYPE_SUBSCRIBE
    await client.send_message(request)
    frame = await client.read_frame(RESPONSE)
    return api_pb2.SerialProxyRequestResponse.FromString(frame).status


@pytest.mark.asyncio
async def test_serial_proxy_hold(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
    unused_tcp_port: int,
) -> None:
    """A live subscriber blocks a hold, a dead one gives way, and a new one can follow."""
    waiter = LineWaiter()
    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as control,
    ):
        entities, _ = await control.list_entities_services()

        async def press(name: str, expected: str) -> None:
            seen = waiter.expect(expected)
            control.button_command(require_entity(entities, name, exact=True).key)
            await waiter.wait(seen)

        async with (
            RawApiClient(unused_tcp_port) as first,
            RawApiClient(unused_tcp_port) as second,
        ):
            await first.connect(client_info="first")
            await second.connect(client_info="second")

            assert await _subscribe(first) == api_pb2.SERIAL_PROXY_STATUS_OK
            await press("hold", "hold attempt: held=0")

            set_mode = api_pb2.SerialProxySetModeRequest()
            set_mode.mode = api_pb2.SERIAL_PROXY_MODE_PROTOCOL
            await first.send_message(set_mode)
            frame = await first.read_frame(RESPONSE)
            response = api_pb2.SerialProxyRequestResponse.FromString(frame)
            assert response.status == api_pb2.SERIAL_PROXY_STATUS_OK

            await press(
                "kill_then_hold",
                "hold over dead client: observed=1 held=1 subscribed=0",
            )
            assert waiter.count("disconnected; ended its session") == 1

            assert await _subscribe(second) == api_pb2.SERIAL_PROXY_STATUS_PORT_IN_USE
            await press("release", "released: held=0 observed=0")
            assert await _subscribe(second) == api_pb2.SERIAL_PROXY_STATUS_OK
            # The new subscriber is live, so it blocks a hold as the first one did
            await press("hold", "hold attempt: held=0")

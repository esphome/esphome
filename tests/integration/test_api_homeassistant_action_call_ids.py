"""Integration test for Home Assistant action call ids and pending responses.

Each action that waits for a response must get a call id no other action uses,
an action dropped before the client subscribed must run on_error and leave no
callback behind,
and calls a disconnected client never answered must run on_error and be freed.
"""

from __future__ import annotations

import asyncio

from aioesphomeapi import APIClient, ButtonInfo, HomeassistantServiceCall
import pytest

from .log_utils import LineWaiter
from .state_utils import require_only_entity
from .types import APIClientConnectedFactory, RunCompiledFunction

CONNECTED_DROPPED = (
    "Home Assistant action 'test.connected_action' dropped; "
    "client has not subscribed to actions (yet)"
)
CONNECTED_FAILED = "Connected action failed: Not sent"
BUTTON_OK = "Button action succeeded"


async def _subscribe(client: APIClient) -> tuple[asyncio.Queue[int], int]:
    """Subscribe to actions; return a queue of button call ids and the button key."""
    calls: asyncio.Queue[int] = asyncio.Queue()

    def on_service_call(call: HomeassistantServiceCall) -> None:
        if call.service == "test.button_action":
            calls.put_nowait(call.call_id)

    client.subscribe_service_calls(on_service_call)
    entities, _ = await client.list_entities_services()
    return calls, require_only_entity(entities, ButtonInfo).key


@pytest.mark.asyncio
async def test_api_homeassistant_action_call_ids(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Responses reach the action that sent the call, and stale ones do nothing."""
    waiter = LineWaiter()

    async with run_compiled(yaml_config, line_callback=waiter.callback):
        async with api_client_connected() as client:
            await waiter.wait_for(CONNECTED_DROPPED, timeout=5.0)
            await waiter.wait_for(CONNECTED_FAILED, timeout=5.0)
            calls, button_key = await _subscribe(client)

            # The dropped connect action must not own the button call's id
            client.button_command(button_key)
            call_id = await asyncio.wait_for(calls.get(), timeout=5.0)
            client.send_homeassistant_action_response(call_id=call_id, success=True)
            await waiter.wait_for(BUTTON_OK, timeout=5.0)
            assert waiter.count("Connected action") == 1  # only its on_error

            # Sent but never answered before the client goes away
            client.button_command(button_key)
            unanswered_id = await asyncio.wait_for(calls.get(), timeout=5.0)

        await waiter.wait_for("Client disconnected", timeout=5.0)
        await waiter.wait_for("Button action failed: Disconnected", timeout=5.0)

        async with api_client_connected() as client:
            await waiter.wait_count(CONNECTED_DROPPED, 2, timeout=5.0)
            await waiter.wait_count(CONNECTED_FAILED, 2, timeout=5.0)
            calls, button_key = await _subscribe(client)

            # The callback for the unanswered call was freed on disconnect
            client.send_homeassistant_action_response(
                call_id=unanswered_id, success=True
            )
            client.button_command(button_key)
            call_id = await asyncio.wait_for(calls.get(), timeout=5.0)
            assert call_id != unanswered_id
            # Answered with an error so a stale success would show as a second line
            client.send_homeassistant_action_response(
                call_id=call_id, success=False, error_message="failed"
            )
            await waiter.wait_for("Button action failed: failed", timeout=5.0)
            assert waiter.count(BUTTON_OK) == 1
            assert waiter.count("Button action failed") == 2
            assert waiter.count("Connected action") == 2

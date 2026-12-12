"""Integration test for Home Assistant action call ids and pending responses.

Each action that waits for a response must get a call id no other action uses,
an action dropped before the client subscribed must run on_error and leave no
callback behind,
and calls a disconnected client never answered must run on_error and be freed.
"""

from __future__ import annotations

import asyncio

from aioesphomeapi import APIClient, ButtonInfo, HomeassistantServiceCall, UserService
import pytest

from .log_utils import LineWaiter
from .state_utils import require_only_entity, require_service
from .types import APIClientConnectedFactory, RunCompiledFunction

CONNECTED_DROPPED = (
    "Home Assistant action 'test.connected_action' dropped; "
    "client has not subscribed to actions (yet)"
)
CONNECTED_FAILED = "Connected action failed: Not sent"
BUTTON_OK = "Button action succeeded"


async def _subscribe(
    client: APIClient,
) -> tuple[asyncio.Queue[tuple[str, int]], int, UserService]:
    """Subscribe to actions; return a queue of (action, call id), the button key and the user action."""
    calls: asyncio.Queue[tuple[str, int]] = asyncio.Queue()

    def on_service_call(call: HomeassistantServiceCall) -> None:
        calls.put_nowait((call.service, call.call_id))

    client.subscribe_service_calls(on_service_call)
    entities, services = await client.list_entities_services()
    return (
        calls,
        require_only_entity(entities, ButtonInfo).key,
        require_service(services, "send_tagged_action"),
    )


def _first_line(waiter: LineWaiter, text: str) -> int:
    return next(i for i, line in enumerate(waiter.lines) if text in line)


async def _next_call(calls: asyncio.Queue[tuple[str, int]], service: str) -> int:
    name, call_id = await asyncio.wait_for(calls.get(), timeout=5.0)
    assert name == service
    return call_id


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
            # An action dropped again from on_error fails on a later loop pass, not in the same sweep
            await waiter.wait_for(
                "Connect retry failed: Not sent, later pass 1", timeout=5.0
            )
            # on_error waits for the next loop pass, so a retry from it cannot recurse
            assert _first_line(waiter, "Connected action played") < _first_line(
                waiter, CONNECTED_FAILED
            )
            calls, button_key, tagged = await _subscribe(client)

            # Two actions with different argument types, both pending, answered in reverse order
            ids: list[int] = []
            for tag in ("a", "b"):
                await client.execute_service(tagged, {"tag": tag})
                ids.append(await _next_call(calls, "test.tagged_action"))
                client.button_command(button_key)
                ids.append(await _next_call(calls, "test.button_action"))
            assert len(set(ids)) == len(ids)
            for call_id in reversed(ids):
                client.send_homeassistant_action_response(call_id=call_id, success=True)
            await waiter.wait_count(BUTTON_OK, 2, timeout=5.0)
            await waiter.wait_for("Tagged action succeeded: a", timeout=5.0)
            assert waiter.count("Tagged action succeeded: b") == 1
            assert waiter.count("Connected action failed") == 1

            # Sent but never answered before the client goes away
            client.button_command(button_key)
            unanswered_id = await _next_call(calls, "test.button_action")

        await waiter.wait_for("Client disconnected", timeout=5.0)
        await waiter.wait_for("Button action failed: Disconnected", timeout=5.0)
        # The retry its on_error starts is not failed by the same cleanup
        await waiter.wait_for("Retry action failed: Not sent", timeout=5.0)
        assert _first_line(waiter, "Button action failed: Disconnected") < _first_line(
            waiter, "Retry action failed: Not sent"
        )
        assert waiter.count("Retry action failed") == 1

        async with api_client_connected() as client:
            await waiter.wait_count(CONNECTED_DROPPED, 2, timeout=5.0)
            await waiter.wait_count(CONNECTED_FAILED, 2, timeout=5.0)
            calls, button_key, _ = await _subscribe(client)

            # The callback for the unanswered call was freed on disconnect
            client.send_homeassistant_action_response(
                call_id=unanswered_id, success=True
            )
            client.button_command(button_key)
            call_id = await _next_call(calls, "test.button_action")
            assert call_id != unanswered_id
            # Answered with an error so a stale success would show as a second line
            client.send_homeassistant_action_response(
                call_id=call_id, success=False, error_message="failed"
            )
            await waiter.wait_for("Button action failed: failed", timeout=5.0)
            assert waiter.count(BUTTON_OK) == 2
            assert waiter.count("Button action failed") == 2
            assert waiter.count("Connected action failed") == 2
            assert waiter.count("Connected action succeeded") == 0

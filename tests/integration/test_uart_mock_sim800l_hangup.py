"""Integration test for the SIM800L recovering after a hang-up and after a missing reply.

A model of the module answers ATH during a call with "NO CARRIER" before "OK", as the
real module does, and late; nothing may be sent before that reply. The incoming call is hung up and a dial is queued when the call ends;
the dial must go out at once instead of waiting for the watchdog. Then one AT+CMGF=1 is
left unanswered; the watchdog must restart the polling instead of waiting for a reply
forever.
"""

from __future__ import annotations

import asyncio

from aioesphomeapi import ButtonInfo
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_uart_mock_sim800l_hangup(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Hang up a call, dial straight after, and recover from an unanswered command."""
    loop = asyncio.get_running_loop()
    waiter = LineWaiter()

    def not_acked() -> list[str]:
        return [line for line in waiter.lines if "Not ack" in line]

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        ring_btn = require_entity(entities, "ring", ButtonInfo)
        drop_btn = require_entity(entities, "drop_reply", ButtonInfo)

        await waiter.wait_for("Registered OK", timeout=10.0)

        # Phase 1: the call is hung up, then a dial is queued when it ends
        call_ended = waiter.expect("Test call ended")
        dialed = waiter.expect("Dial command received: ATD+15550002;")
        client.button_command(ring_btn.key)
        await waiter.wait(call_ended, 5.0, "Call did not end")
        ended_at = loop.time()
        await waiter.wait(dialed, 5.0, "Dial not sent")
        # The watchdog would only send it after at least two 1 s update intervals
        assert loop.time() - ended_at < 1.0, (
            f"Dial was delayed; log: {waiter.lines[-20:]}"
        )
        assert not not_acked(), f"NO CARRIER taken as a reply: {not_acked()}"
        early = [line for line in waiter.lines if "Sent before the ATH reply" in line]
        assert not early, f"Sent while waiting for the ATH reply: {early}"

        # Phase 2: one AT+CMGF=1 gets no reply; the polling must start again
        dropped = waiter.expect("Reply to AT+CMGF=1 dropped")
        client.button_command(drop_btn.key)
        await waiter.wait(dropped, 5.0, "AT+CMGF=1 not sent")
        timed_out = waiter.expect("No reply in state")
        resent = waiter.expect("S: AT+CMGF=1")
        await waiter.wait(timed_out, 6.0, "Missing reply not logged")
        await waiter.wait(resent, 6.0, "Polling did not restart")

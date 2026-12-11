"""Integration test: template number, text and datetime set_action automations get the requested value."""

from __future__ import annotations

import asyncio

from aioesphomeapi import (
    ButtonInfo,
    DateInfo,
    NumberInfo,
    NumberState,
    TextInfo,
    TextState,
    TimeInfo,
)
import pytest

from .log_utils import LineWaiter
from .state_utils import (
    require_entity,
    require_only_entity,
    subscribe_after_initial_states,
)
from .types import APIClientConnectedFactory, RunCompiledFunction

TEXT_VALUES = ["hello", "", "x" * 200]


@pytest.mark.asyncio
async def test_template_set_actions(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Each set_action runs with the requested value, also after a delay."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        number = require_only_entity(entities, NumberInfo)
        text = require_only_entity(entities, TextInfo)
        date = require_only_entity(entities, DateInfo)
        time_entity = require_only_entity(entities, TimeInfo)
        sub = await subscribe_after_initial_states(client, entities)

        # control() starts the action, which pauses on its 200 ms delay, and publishes the
        # optimistic state at once, so on_value logs before the action does
        loop = asyncio.get_running_loop()
        state_log = waiter.expect("number on_value 42.5")
        number_log = waiter.expect("number set_action 42.5")
        number_state = sub.waiter.next_state(key=number.key, state_type=NumberState)
        sent = loop.time()
        client.number_command(number.key, 42.5)
        assert (await number_state).state == 42.5
        state_line = await waiter.wait(state_log)
        action_line = await waiter.wait(number_log)
        assert waiter.lines.index(state_line) < waiter.lines.index(action_line)
        # Read after the await, so it can only be late; the host scheduler truncates to whole ms
        assert loop.time() - sent >= 0.19

        for value in TEXT_VALUES:
            text_log = waiter.expect(f"text set_action len={len(value)} [{value}]")
            text_state = sub.waiter.next_state(key=text.key, state_type=TextState)
            client.text_command(text.key, value)
            assert (await text_state).state == value
            await waiter.wait(text_log, timeout=2.0)

        date_log = waiter.expect("date set_action 2024-02-29")
        client.date_command(date.key, 2024, 2, 29)
        await waiter.wait(date_log)

        time_log = waiter.expect("time set_action 07:08:09")
        client.time_command(time_entity.key, 7, 8, 9)
        await waiter.wait(time_log)

        datetime_log = waiter.expect("datetime set_action 2024-02-29 23:59:58")
        client.button_command(require_entity(entities, "set_datetime", ButtonInfo).key)
        await waiter.wait(datetime_log)

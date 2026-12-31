"""Integration test verifying the off phase of an effect reaches an ON/OFF-only light.

Regression test for https://github.com/esphome/esphome/issues/17873. A strobe effect
encodes its dark phase as `brightness = 0` while keeping `state = true`, so that the
effect keeps running instead of being stopped by an explicit turn-off. On a dimmable
light that works, because the output is driven by `state * brightness`. On a binary
light the dark phase used to be dropped, so the output stayed on forever.

Effect ticks are published with `publish: false` (so Home Assistant isn't spammed with
every frame), so the effect's actual output can't be observed via API state broadcasts.
Instead, this test reads the output component's log lines, which are written on every
update regardless of the publish flag.

The output log line is emitted strictly after the API state response: `perform()`
publishes inline, but the write is deferred to the next `LightState::loop()` iteration
and then has to cross the subprocess stdout pipe. So a future is armed *before* each
command and awaited afterwards, rather than reading the last observed value.
"""

from __future__ import annotations

import asyncio
import re
from typing import Any

from aioesphomeapi import APIClient, ColorMode, LightState
import pytest

from .log_utils import LineWaiter
from .state_utils import (
    StateSubscription,
    require_entity,
    subscribe_after_initial_states,
)
from .types import APIClientConnectedFactory, RunCompiledFunction

OUTPUT_PATTERN = re.compile(r"BINARY_OUTPUT:(YES|NO)")


async def output_on(waiter: LineWaiter, output: asyncio.Future[re.Match[str]]) -> bool:
    """Await an output write armed with ``expect`` and return whether it switched on."""
    match = await waiter.wait(output, 5.0, "No output write logged")
    return match.group(1) == "YES"


async def send_and_wait(
    client: APIClient, sub: StateSubscription, key: int, **kwargs: Any
) -> LightState:
    """Send a light command and return the light's next state."""
    next_light = sub.waiter.next_state(key, LightState)
    client.light_command(key=key, **kwargs)
    return await next_light


@pytest.mark.asyncio
async def test_light_binary_effect_off_phase(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A strobe effect must drive a binary light's output both on and off."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        light = require_entity(entities, "test_binary_light", exact=True)

        # ESPHome sends the current state of every entity right after connecting; drain
        # that initial burst so it can't be mistaken for the response to a command below.
        sub = await subscribe_after_initial_states(client, entities)

        # A plain turn-on must drive the output on -- brightness defaults to 100% and
        # must not be mistaken for a dark phase.
        output = waiter.expect(OUTPUT_PATTERN)
        state = await send_and_wait(client, sub, light.key, state=True)
        assert state.state is True
        assert await output_on(waiter, output) is True, (
            "Plain turn-on did not switch the output on"
        )

        # Run the strobe effect; both phases must reach the output.
        start = len(waiter.lines)
        state = await send_and_wait(client, sub, light.key, effect="Fast Strobe")
        assert state.effect == "Fast Strobe"
        # Let several effect cycles run (each phase is 50ms in the fixture).
        await asyncio.sleep(1.0)

        observed = [
            m.group(1) == "YES"
            for line in waiter.lines[start:]
            if (m := OUTPUT_PATTERN.search(line))
        ]
        assert True in observed, (
            f"Strobe effect never switched the output on -- got {observed}"
        )
        assert False in observed, (
            f"Strobe effect never switched the output off; its dark phase was lost -- "
            f"got {observed}"
        )

        # Stopping the effect must leave the light usable.
        state = await send_and_wait(client, sub, light.key, effect="None")
        assert state.effect == "None"
        output = waiter.expect(OUTPUT_PATTERN)
        state = await send_and_wait(client, sub, light.key, state=True)
        assert state.state is True
        assert await output_on(waiter, output) is True, (
            "Light stayed off after the effect stopped"
        )

        # An explicit turn-off still switches the output off.
        output = waiter.expect(OUTPUT_PATTERN)
        state = await send_and_wait(client, sub, light.key, state=False)
        assert state.state is False
        assert await output_on(waiter, output) is False, (
            "Turn-off did not switch the output off"
        )

        # A plain turn-on resumes the effect, but not one that names a color mode, as Home Assistant's does
        # Values that the light doesn't support make no difference
        for values, effect in (
            ({}, "Fast Strobe"),
            ({"rgb": (1.0, 0.0, 0.0)}, "Fast Strobe"),
            ({"transition_length": 1.0}, "Fast Strobe"),
            ({"color_mode": ColorMode.ON_OFF}, "None"),
            ({"color_mode": ColorMode.ON_OFF, "rgb": (1.0, 0.0, 0.0)}, "None"),
        ):
            await send_and_wait(
                client, sub, light.key, state=True, effect="Fast Strobe"
            )
            await send_and_wait(client, sub, light.key, state=False)
            state = await send_and_wait(client, sub, light.key, state=True, **values)
            assert state.effect == effect, values


@pytest.mark.shared_yaml("light_binary_only")
@pytest.mark.asyncio
async def test_light_binary_zero_brightness_is_recoverable(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Zero brightness on an ON/OFF light must not leave it permanently stuck off.

    An ON/OFF light has no brightness capability, so `turn_on` with 0% brightness has
    no representable "on but dark" state. It must switch the output off and report the
    light as off, and a later plain turn-on must bring it back.
    """
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        light = require_entity(entities, "test_binary_light", exact=True)

        sub = await subscribe_after_initial_states(client, entities)

        output = waiter.expect(OUTPUT_PATTERN)
        state = await send_and_wait(client, sub, light.key, state=True)
        assert state.state is True
        assert await output_on(waiter, output) is True

        # Turning on at 0% brightness has no representable "on but dark" state here,
        # so the light must switch off and report itself as off.
        output = waiter.expect(OUTPUT_PATTERN)
        state = await send_and_wait(client, sub, light.key, state=True, brightness=0.0)
        assert await output_on(waiter, output) is False, (
            "Zero brightness did not switch the output off"
        )
        assert state.state is False, (
            "Light reported itself as on while its output was off"
        )

        # A plain turn-on must recover -- the stored zero brightness must not persist.
        output = waiter.expect(OUTPUT_PATTERN)
        state = await send_and_wait(client, sub, light.key, state=True)
        assert state.state is True
        assert await output_on(waiter, output) is True, (
            "Light was left permanently off by a zero-brightness turn-on"
        )


@pytest.mark.shared_yaml("light_binary_only")
@pytest.mark.asyncio
async def test_light_binary_drops_unsupported_values(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """An ON/OFF light drops the values it cannot show and still switches."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        light = require_entity(entities, "test_binary_light", exact=True)
        sub = await subscribe_after_initial_states(client, entities)

        # The state from restore_mode; an on/off light restores nothing else
        assert sub.initial_states[light.key].state is True
        assert sub.initial_states[light.key].color_mode == ColorMode.ON_OFF
        # The fixture asks for seven values, a color mode, a transition and an effect on boot
        for warning, count in (
            ("brightness and color not supported", 8),
            ("transitions not supported", 1),
            ("invalid effect index 1", 1),
        ):
            assert waiter.count(warning) == count, warning
        # A lambda can still set levels, which on/off lights read back as full, or 0 for a color temperature
        assert any("VALUES: 1.00 1.00 1.00 0.00" in line for line in waiter.lines)

        async def turn_on(**kwargs: Any) -> tuple[LightState, list[str]]:
            """Turn the light on from off; return its state and the warnings it logged."""
            start = len(waiter.lines)
            for state in (False, True):
                output = waiter.expect(OUTPUT_PATTERN)
                result = await send_and_wait(
                    client, sub, light.key, state=state, **(kwargs if state else {})
                )
                assert result.state is state
                assert await output_on(waiter, output) is state
            return result, [
                line for line in waiter.lines[start:] if "not supported" in line
            ]

        plain, warnings = await turn_on(color_mode=ColorMode.ON_OFF)
        assert plain.color_mode == ColorMode.ON_OFF
        assert not warnings

        for values in ({"brightness": 0.5}, {"color_mode": ColorMode.RGB}):
            state, warnings = await turn_on(**values)
            assert state == plain, values
            assert len(warnings) == 1, values
            assert "brightness and color not supported" in warnings[0]

        # The API reads no other value in a build with only on/off lights
        for values in (
            {"color_brightness": 0.5},
            {"rgb": (1.0, 0.0, 0.0)},
            {"white": 0.5},
            {"color_temperature": 200.0},
            {"cold_white": 0.5},
            {"warm_white": 0.5},
            {"transition_length": 1.0},
        ):
            state, warnings = await turn_on(**values)
            assert state == plain, values
            assert not warnings, values

        # A flash needs no brightness: switched for a moment, then back
        start = len(waiter.lines)
        for flash_state in (False, True):
            output = waiter.expect(OUTPUT_PATTERN)
            await send_and_wait(client, sub, light.key, state=not flash_state)
            assert await output_on(waiter, output) is not flash_state
            flashed = waiter.expect(f"BINARY_OUTPUT:{'YES' if flash_state else 'NO'}")
            restored = waiter.expect(f"BINARY_OUTPUT:{'NO' if flash_state else 'YES'}")
            reported = [
                sub.waiter.expect(lambda s, on=on: s.key == light.key and s.state is on)
                for on in (flash_state, not flash_state)
            ]
            client.light_command(key=light.key, state=flash_state, flash_length=0.2)
            await waiter.wait(flashed, 5.0, f"No flash to {flash_state}")
            await waiter.wait(
                restored, 5.0, f"No return from the flash to {flash_state}"
            )
            for report in reported:
                await report
        # The light is off here; a second flash ends the first one and returns to off too, as does a plain call
        for ending in ({"state": True, "flash_length": 0.2}, {"state": False}):
            flashed = waiter.expect("BINARY_OUTPUT:YES")
            client.light_command(key=light.key, state=True, flash_length=30.0)
            await waiter.wait(flashed, 5.0, "The long flash did not start")
            restored = waiter.expect("BINARY_OUTPUT:NO")
            client.light_command(key=light.key, **ending)
            await waiter.wait(restored, 5.0, f"The flash did not end with {ending}")
        assert not any("not supported" in line for line in waiter.lines[start:])


@pytest.mark.shared_yaml("light_binary_only")
@pytest.mark.asyncio
async def test_light_binary_ignores_effect_names(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A build without effects lists none and drops an effect name, not the rest of the call."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        light = require_entity(entities, "test_binary_light", exact=True)
        assert list(light.effects) == []
        sub = await subscribe_after_initial_states(client, entities)

        for effect, target in (("Rainbow", False), ("None", True)):
            output = waiter.expect(OUTPUT_PATTERN)
            state = await send_and_wait(
                client, sub, light.key, state=target, effect=effect
            )
            assert state.state is target
            assert state.effect == ""
            assert await output_on(waiter, output) is target
        assert waiter.count("no such effect") == 0

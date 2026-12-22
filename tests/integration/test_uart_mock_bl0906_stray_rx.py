"""A BL0906 that leaves a stray byte in the receive buffer keeps reading."""

from __future__ import annotations

import asyncio

from aioesphomeapi import EntityState, SensorInfo
import pytest

from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction

# Register addresses of channels 1 to 6: (current, power, energy)
CHANNEL_REGISTERS = (
    (0x0D, 0x23, 0x30),
    (0x0E, 0x24, 0x31),
    (0x0F, 0x25, 0x32),
    (0x10, 0x26, 0x33),
    (0x13, 0x29, 0x36),
    (0x14, 0x2A, 0x37),
)
IREF = 1.097 / (12875 * 1 * (5.1 + 5.1) * 1000 / 2000)
PREF = 1.097 * 1.097 * 100000 / (40.41259 * ((5.1 + 5.1) * 1000 / 2000) * 100 * 1000)
EREF = (
    4194304
    * 0.032768
    * 16
    / (
        3600000
        * 16
        * (
            40.4125
            * ((5.1 + 5.1) * 1000 / 2000)
            * 100
            * 1000
            / (1.097 * 1.097 * 100000)
        )
    )
)


@pytest.mark.asyncio
async def test_uart_mock_bl0906_stray_rx(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A stray received byte does not stop the read cycle; every channel reads its own registers."""
    lines: list[str] = []
    states: dict[int, EntityState] = {}

    async with (
        run_compiled(yaml_config, line_callback=lines.append),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        temperature = require_entity(entities, "temperature", SensorInfo)
        voltage = require_entity(entities, "voltage", SensorInfo)
        channels = [
            tuple(
                require_entity(entities, f"ch{n}_{kind}", SensorInfo)
                for kind in ("current", "power", "energy")
            )
            for n in range(1, 7)
        ]

        client.subscribe_states(lambda state: states.__setitem__(state.key, state))

        def state_of(entity: SensorInfo) -> float | None:
            state = states.get(entity.key)
            return None if state is None or state.missing_state else state.state

        try:
            async with asyncio.timeout(10.0):
                while any(
                    state_of(entity) is None
                    for entity in (voltage, *(e for ch in channels for e in ch))
                ):
                    await asyncio.sleep(0.05)
        except TimeoutError:
            pytest.fail(f"Missing readings; log: {lines[-20:]}")

        assert any("RX inject 5 bytes" in x for x in lines), "stray byte not sent"
        assert state_of(temperature) == pytest.approx(10.0, abs=0.01)
        uref = 1.097 * 100000 / (13162 * 100 * 1000)
        assert state_of(voltage) == pytest.approx(0x2A1B3C * uref, rel=1e-5)
        assert not any("Junk on wire" in x for x in lines)
        # The mock answers each register with address * 1000
        for n, (entities_of, registers) in enumerate(
            zip(channels, CHANNEL_REGISTERS, strict=True), start=1
        ):
            for entity, address, ref in zip(
                entities_of, registers, (IREF, PREF, EREF), strict=True
            ):
                assert state_of(entity) == pytest.approx(
                    address * 1000 * ref, rel=1e-5
                ), f"channel {n} {entity.object_id}"
